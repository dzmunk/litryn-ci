#ifndef LITRYN_PAGINATION_H
#define LITRYN_PAGINATION_H
#include "block_layout.h"
#include "edit_map.h"
#include "line_compose.h"
#include "page_geometry.h"
#include "paragraph_record.h"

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
    /* A list's marker's line: how many lines after it the line it marks is, whose position this
     * is and whose baseline it stands on; else 0. */
    size_t marks;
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

/* A balanced frame (`column-balance`, LANGUAGE §5; litryn_paragraph_optimizer_view.balance):
 * columns [first_column, + column_count), two or more and every column of one frame, each holding
 * `extent`, less than its box holds. column_count zero: none. */
typedef struct litryn_publishing_flow_balance
{
    size_t first_column, column_count;
    litryn_layout_unit extent;
} litryn_publishing_flow_balance;

/* A paragraph's place in a table (LANGUAGE §8), litryn_paragraph_setup.cell: the same bits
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

/* A row's part of its table (litryn_paragraph_setup.row_role; litryn_paragraph_flow's). */
enum
{
    LITRYN_PUBLISHING_ROW_BODY = 0,
    LITRYN_PUBLISHING_ROW_HEADER = 1,
    LITRYN_PUBLISHING_ROW_FOOTER = 2
};

/* A column's footnote area (LANGUAGE §8; litryn_publishing_flow_plan.areas): the thread column
 * it is the foot of, its height, below the plan's note_gap, and its lines among all the plan's,
 * which it holds where every line of the text is placed. */
typedef struct litryn_publishing_flow_area
{
    size_t column;
    litryn_layout_unit height;
    size_t first_line, line_count;
} litryn_publishing_flow_area;

/* A footnote in a plan's lines: the text's line its mark stands in, and its own first line. */
typedef struct litryn_publishing_flow_note
{
    size_t mark_line, first_line;
} litryn_publishing_flow_note;

/* Where composition had a paragraph start, in the coordinates of its positions (`column`, `from`),
 * and, when it kept the paragraphs [paragraph, end), `end` at most the limit asked for, as its last
 * composition set them and moved them together inside that column, where the last of them left it
 * (`to`). `end` is the paragraph itself for one it placed. */
typedef struct litryn_publishing_flow_carry
{
    size_t end, column;
    litryn_layout_unit from, to;
} litryn_publishing_flow_carry;

/* A block a text wrap made for composition, in the thread's column `column`. */
typedef struct litryn_publishing_flow_block
{
    size_t column;
    litryn_publishing_wrap_block block;
} litryn_publishing_flow_block;

typedef struct litryn_publishing_flow_plan
{
    /* Borrowed readers over the selected plan. Read a line's position
     * only where placement actually checks it. A flow whose plan is `plain` reads them for as
     * long as its lines are read (litryn_publishing_flow_rebind). */
    litryn_publishing_flow_position (*position_at)(const void *user, size_t line);
    const void *position_user;
    size_t line_count;
    /* A line's position is all of its place but for the stretch a wrap or a shaped frame leaves it:
     * no paragraph has lanes, stands in a table or at a column's edge. The flow checks that and
     * holds no lines, only those stretches, unless a frame aligns or grows
     * (litryn_publishing_flow_lines). */
    bool plain;
    /* With `plain`, optional: what composition carried, by position_user; what a flow reads to take
     * from the last one (litryn_publishing_flow_request.previous). */
    litryn_publishing_flow_carry (*carried_at)(const void *user, size_t paragraph, size_t limit);
    /* With carried_at, the blocks text wraps made for composition, the graph's and those of the
     * text's own objects, block_count of them, by position_user and number, ascending by column.
     * They tell where the wraps are as they were for the last flow; what a line is checked against
     * the flow reads itself. */
    litryn_publishing_flow_block (*block_at)(const void *user, size_t block);
    size_t block_count;
    /* Optional: each input paragraph's record (litryn_paragraph_record), of every paragraph of
     * the layout, its values checked where it is made; record_has states which inputs the records
     * have where placement reads that (LITRYN_PARAGRAPH_HAS_*), and each one's values are zero
     * (none) without them. NULL: no paragraph has any. Placement reads, of a paragraph's record:
     * - its break (setup.break_before), resolved as the frame producer resolves it: 0 continue,
     *   1 column, 2 frame, 3 page, 4 left page, 5 right page (the column box's side); one the
     *   position already satisfies does nothing;
     * - its keeps as the frames state them (frame_keep), checked on placed lines apart from the
     *   composer's;
     * - its indent and hanging marker end, as text layout reads them, and its first line's indent
     *   (setup.line_indents[0]), signed, which narrows its first line;
     * - its drop cap (setup.cap): a cap's lines after its first are narrowed by its width, and a
     *   footnote's paragraph shorter than its cap ends its pitch per missing line below its last
     *   line;
     * - its kept before-space (setup.kept_before): the part of its before-space, at most all of
     *   it, a column's top keeps, a paragraph box's top inset;
     * - its lanes (litryn_publishing_flow_split, plan_split);
     * - with keeps, its place in a table (LANGUAGE §8, setup.cell) and its row's least height
     *   (setup.row_height). A row's cells stand side by side from its top in one column; once its
     *   height is known, a cell aligned to the center or the bottom moves its placed lines down by
     *   the half or the whole of what it leaves, a half rounded down;
     * - with cells, the space above the table it opens and below the one it closes
     *   (setup.table_spaces);
     * - with cells, its row's part of its table (setup.row_role, LITRYN_PUBLISHING_ROW_*; without
     *   ROW_ROLES every row a body row). Checked apart from the optimizer: the header rows' extent
     *   is measured where they stand, in one column, from the first's top to the last's foot; a
     *   body row after a body row in another column opens a part at that column's top, its rows
     *   below that extent (left for the header rows repeated there); the footer rows' extent,
     *   measured as theirs, must fit below the last row of every part before a break (where they
     *   are repeated);
     * - with cells, the rows its cell spans when more than one (setup.row_span; zero: one).
     *   Checked as the optimizer places it: a spanning cell stands from its row's top and ends no
     *   lower than the last row it spans, whose cells it then aligns within;
     * - with cells, a quarter-turned cell's measure (setup.cell_measure), zero for every other.
     *   Its lines stand from its row's top down, one after another with its paragraphs' whole
     *   spacing, unbounded by the column, their measure it less their indents; they leave the
     *   column where the row's top is, and the cell ends its top inset, measure and bottom inset
     *   below the row's top, as an upright cell ends below its last line: a cell aligned to the
     *   center or bottom moves them by the half or the whole of what the row leaves below that
     *   end;
     * - with SPANS and regions, the columns it spans (setup.span_columns; zero or one: none),
     *   which its lines' regions hold, a frame of fewer columns all of them;
     * - with GRID, whether it stands on the document's baseline grid (setup.grid_align; the
     *   publishing model's, LANGUAGE §4). An aligned paragraph's lines stand where
     *   litryn_layout_grid_place puts them from their column's grid origin (its top within its
     *   frame: a span band's top, else zero), except a table's, those beside a drop cap after its
     *   first, a marker's and the virtual suffix's; a split paragraph's band top likewise, each
     *   with grid_tolerance (text layout's LITRYN_LAYOUT_GRID_TOLERANCE);
     * - with ANCHORS, 1 for a paragraph of an object at its column's top, 2 at its bottom, zero
     *   otherwise (setup.anchor, LANGUAGE §5). Its lines are placed as written, then, a column at
     *   a time, each maximal run of consecutive lines of one edge (no list marker among them)
     *   moves to the column's top or foot, stacked in order, apart from what follows it by its
     *   last paragraph's after-space, cut to what the column left below it, when its last line
     *   ends that paragraph; the column's other lines move past the blocks, a marker with the
     *   line after it. The positions are checked after the move; each block keeps with its
     *   anchor, the line after it (keeps). A table's lines move as any other's. Not with
     *   footnotes, header or footer rows, lanes, spans, the grid or balance;
     * - with FIRST_METRICS, its cap height and x-height (setup.first_metrics). A line at the top
     *   of a column of a frame with a `first-baseline`
     *   (litryn_publishing_frame.first_baseline), in no band below its frame's top, of no split
     *   paragraph, table or object at a column's edge and no drop cap's line after its first,
     *   stands with its baseline that offset below the column's top (`leading` is the line's
     *   own, its strut's height), its own top above it by its height above its baseline (above
     *   the column's top when that is more); then on the grid when aligned. Without them every
     *   line by its own height;
     * - with FIRST_FLOORS, its first floor (setup.first_floor): where the frame's
     *   `first-baseline` is ascent, such a line stands with its baseline the larger of its
     *   paragraph's floor and its content's ascent (litryn_line_geometry_line.content_ascent)
     *   below the column's top; a negative floor, or none, by its own height. */
    litryn_paragraph_record_fn record_at;
    void *record_user;
    unsigned record_has;
    /* Resolved floors, applied before before-spacing. */
    size_t (*start_region_at)(const void *user, size_t paragraph);
    const void *start_region_user;
    size_t start_region_count;
    /* The story opens a page of its own (a paginate's text, litryn_paragraph_flow.opens_page):
     * the first column's top keeps the before-space as after an explicit page break. */
    bool opens_page;
    /* Optional: the frame whose columns balance, which must hold the last line with nothing
     * overset. Its columns hold its extent wherever a column's box would: fit, spacing cuts and
     * tops. */
    litryn_publishing_flow_balance balance;
    /* Optional with spans (`span`, LITRYN_PARAGRAPH_HAS_SPANS): the regions the positions name, as
     * composition made them, in thread order, each frame's bands from its top down, a band of
     * columns a region per column and a span band one. A paragraph of another
     * class than the region holding the cursor closes that band and starts in the next; a band
     * change ends a keep-with-next chain, and a span region below another band keeps its
     * before-space. */
    const litryn_publishing_flow_region *regions;
    size_t region_count;
    litryn_layout_unit grid_tolerance; /* With GRID, the records' grid_align. */
    /* Optional footnotes (LANGUAGE §8): the areas, one per column at most, columns ascending,
     * each appended after the thread's columns as a column of its own at its column's foot, as
     * wide as the thread's narrowest column from its left, note_gap and then `height` of note
     * lines, which holds its text above it; the notes' lines
     * name those columns (the thread's columns and then the areas, the virtual suffix after both),
     * each line's block_start counted from the area's top, the gap included. note_count notes,
     * asked for by number (note_at), both of their lines ascending. A note's
     * first line, placed, stands in the area of its mark's line's column, and the notes' lines
     * follow one another through the areas; all of them are unplaced when any text line is. */
    const litryn_publishing_flow_area *areas;
    size_t area_count;
    litryn_layout_unit note_gap;
    litryn_publishing_flow_note (*note_at)(const void *user, size_t note);
    const void *note_user;
    size_t note_count;
    size_t note_paragraph; /* The bodies' first paragraph, the text's paragraphs before it. */
} litryn_publishing_flow_plan;

typedef struct litryn_publishing_flow_result litryn_publishing_flow_result;

/* An object of the flow's own text the text is set around: its page, the frame it stands in, its
 * box (left, top, right, bottom) in that frame's own coordinates, and its wrap. */
typedef struct litryn_publishing_flow_object
{
    size_t page, frame;
    litryn_layout_unit box[4];
    const litryn_publishing_wrap *wrap;
} litryn_publishing_flow_object;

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
    /* Optional, borrowed during build: the text's own objects with a wrap, object_count of them,
     * ascending by page, whose wraps reach its columns as the graph's do. */
    const litryn_publishing_flow_object *objects;
    size_t object_count;
    /* Optional, with a plan that is plain and tells what composition carried: the same story's
     * last flow, of which only its own columns are read (the chains it borrowed may be gone), and
     * the caller's proof of what stands: every paragraph outside `stretches` has the inputs it had
     * there (its block layout and composed lines, and its values in the plan) and starts where it
     * did. The flow then (PUBLISHING "Proportionate updates"):
     * - takes the last one's placement of the text between two stretches, as far as placing stands
     *   where composition says it starts, and the columns it stands in, the wraps reaching its
     * lines and what placement reads of the plan are the last flow's;
     * - in a stretch, checks a run of paragraphs composition moved together once, against its
     *   column, where no wrap meets them, and places the others;
     * - takes each footnote area that is the last flow's, holding the lines it held, and places the
     *   others. */
    const litryn_publishing_flow_result *previous;
    const litryn_paragraph_stretches *stretches;
    /* Every line is held as it was placed, for the oracle of a flow that holds none. */
    bool hold_lines;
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
    /* Of a flow that holds no lines: its lines set in a stretch of the column, beside a wrap or in
     * a shaped frame, in the result's own list; count zero otherwise. */
    size_t beside_first, beside_count;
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

/* Paragraphs [from, end) a flow placed one by one, and the lines it placed of them: every one, but
 * of a footnote's paragraph those in the areas it placed. */
typedef struct litryn_publishing_flow_run
{
    size_t from, end, first_line, end_line;
} litryn_publishing_flow_run;

typedef struct litryn_publishing_flow_view
{
    const litryn_publishing *publishing;
    const litryn_block_layout_result *layout;
    size_t story;
    const litryn_publishing_flow_column *columns;
    size_t column_count;
    const litryn_publishing_flow_line *lines; /* NULL for a flow that holds none: read them with a
                                                 litryn_publishing_flow_lines. */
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
    /* With a previous flow (litryn_publishing_flow_request.previous) that could be taken from: the
     * paragraphs not placed one by one, their placement taken from it or moved together, in
     * moved_runs runs; else zero. */
    size_t taken_paragraphs, moved_runs;
    /* The paragraphs placed one by one, placed_paragraphs of them, as placed_run_count runs in
     * order. */
    size_t placed_paragraphs;
    const litryn_publishing_flow_run *placed_runs;
    size_t placed_run_count;
    /* The lines that do not stand where they stood in the previous flow, as runs of its lines and
     * of these, the runs in order and apart: every line outside them is that flow's in the same
     * column and place, its number moved by the growth of the runs before it. One run of every line
     * where nothing was taken. */
    litryn_edit_index line_changes;
    /* Alignment or anchored objects may have moved lines after placement. */
    bool realigned;
    bool lanes; /* A line is set in a box that is not its column's. */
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
 * from (the same content, so the same pages, frames and columns), which it now borrows instead, and
 * its plan's positions through `position_user`; NULL for either keeps it. */
void litryn_publishing_flow_rebind(litryn_publishing_flow_result *, const litryn_publishing *,
                                   const void *position_user);
litryn_result litryn_publishing_flow_get(const litryn_publishing_flow_result *,
                                         litryn_publishing_flow_view *);

/* Reads a flow's lines by number: those it holds, else each where its plan put it, in its column's
 * box or its stretch of it, with its block layout's extent and its composed measure. In constant
 * time while reading in
 * order. Set up in place and not copied; valid while the flow and what it borrows are. */
typedef struct litryn_publishing_flow_lines
{
    const litryn_publishing_flow_result *flow;
    litryn_block_layout_reader blocks;
    litryn_line_compose_view composed;
    litryn_line_compose_line_reader measures;
} litryn_publishing_flow_lines;

litryn_result litryn_publishing_flow_read(const litryn_publishing_flow_result *,
                                          litryn_publishing_flow_lines *);
/* Line `line`, below the view's line_count. */
litryn_publishing_flow_line litryn_publishing_flow_line_at(litryn_publishing_flow_lines *,
                                                           size_t line);
#endif
