#ifndef LITRYN_PAGINATION_H
#define LITRYN_PAGINATION_H
#include "edit_map.h"
#include "line_geometry.h"
#include "page_geometry.h"

/* Private logical content pages. Signed Q31.32 inches, positive downward;
 * page-local origin zero. No width, margins, paper/device or reflow semantics. */
typedef struct litryn_pagination_request
{
    const litryn_line_geometry *geometry;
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
    size_t input_line; /* The composition's. */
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
    const litryn_line_geometry *geometry;
    litryn_layout_unit page_block_extent;
    const litryn_pagination_page *pages;
    size_t page_count;
    const litryn_pagination_line *lines;
    size_t line_count;
} litryn_pagination_view;

/* The paragraphs of a text in no frame stacked one after another from zero, each line below the one
 * before it, between its paragraph's space before and after. */
typedef struct litryn_pagination_stack
{
    litryn_line_geometry_reader read;
    size_t line, paragraph;        /* The next ones. */
    size_t left;                   /* Lines of the paragraph before `paragraph`. */
    litryn_layout_unit end, after; /* Where what was read ends, and the space that follows it. */
} litryn_pagination_stack;

typedef struct litryn_pagination_stacked_line
{
    size_t paragraph;
    litryn_layout_unit block_start, baseline, block_end;
} litryn_pagination_stacked_line;

litryn_result litryn_pagination_stack_open(const litryn_line_geometry *, litryn_pagination_stack *);
/* The next line, or none (*more false) past the last one, where `end` is the stack's extent. */
litryn_result litryn_pagination_stack_next(litryn_pagination_stack *,
                                           litryn_pagination_stacked_line *out, bool *more);
/* The extent of the whole stack and, optionally, how much of it is space: every line is
 * measured. */
litryn_result litryn_pagination_extent(const litryn_line_geometry *, litryn_layout_unit *extent,
                                       litryn_layout_unit *space);

/* Partitions the complete block interval, retaining all spacing, including blank
 * pages. Lines are atomic: a cutting nominal boundary moves to the line start;
 * an oversized line at page start produces one overfull page. No callbacks.
 * Owns only result/page/line storage, borrows geometry; destroy before geometry.
 * Complete lower topology is validated first. Every failure leaves report
 * untouched. Invalid topology/request is INVALID_ARGUMENT; arithmetic/output
 * count overflow is LIMIT. Known line storage is reserved once; pages grow
 * geometrically. Zero flow extent yields no pages or lines. */
litryn_result litryn_pagination_build(litryn_allocator, const litryn_pagination_request *,
                                      litryn_pagination_report *);
void litryn_pagination_destroy(litryn_pagination_result *);
litryn_result litryn_pagination_get(const litryn_pagination_result *, litryn_pagination_view *);

/* A story's text in the columns of its frame thread. Composition has chosen every line's column and
 * where in it the line stands; the flow makes the columns from the graph, tells which lines each
 * holds, moves those of a frame with a `vertical-align` or an object at a column's top or foot, and
 * reads any line in page coordinates. It places nothing a second time and knows no other rule of
 * layout. */
typedef struct litryn_publishing_flow_position
{
    /* The thread's columns and then its footnote areas; their count or more where none holds it. */
    size_t column;
    litryn_layout_unit block_start; /* From the column's top. */
    /* The stretch of the column it is set in, from the column's left; zeros for all of it. */
    litryn_layout_unit left, right;
    /* A split paragraph's line: that stretch is its lane, and from `top` to `bottom` below the
     * column's top stand its paragraph's lines in the column. */
    bool lane;
    litryn_layout_unit top, bottom;
    /* A list's marker's line: how many lines after it the line it marks is, whose column and place
     * this is and whose baseline it stands on, in its column's whole width; else 0. */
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

/* A balanced frame (`column-balance`, LANGUAGE §5; litryn_paragraph_optimizer_view.balance): its
 * columns [first_column, + column_count) hold `extent` each, less than their boxes do. column_count
 * zero: none. */
typedef struct litryn_publishing_flow_balance
{
    size_t first_column, column_count;
    litryn_layout_unit extent;
} litryn_publishing_flow_balance;

/* A column's footnote area (LANGUAGE §8): the thread column it is the foot of, its height below
 * the plan's note_gap, and its lines, the first area's from the first footnote's line on and each
 * other's from where the one before it ends. */
typedef struct litryn_publishing_flow_area
{
    size_t column;
    litryn_layout_unit height;
    size_t first_line, line_count;
} litryn_publishing_flow_area;

/* A line of an object at its column's top or foot (`anchor: top` and `bottom`, LANGUAGE §5). */
enum
{
    LITRYN_PUBLISHING_FLOW_EDGE_NONE,
    LITRYN_PUBLISHING_FLOW_EDGE_TOP,
    LITRYN_PUBLISHING_FLOW_EDGE_FOOT
};

typedef struct litryn_publishing_flow_edge
{
    unsigned char edge; /* LITRYN_PUBLISHING_FLOW_EDGE_*. */
    /* Where it is its paragraph's last line, what that takes below it of its drop cap, as part of
     * the object, then the space the paragraph has below it; else zero. */
    litryn_layout_unit rest, after;
} litryn_publishing_flow_edge;

/* An auto-size column is measured after moving its top objects. Before
 * the move it can need more space, or a gap that ends up between lines can
 * still be at the foot. Both passes compose and move against the same
 * capacity. The column box itself always keeps its physical height. */
static inline litryn_layout_unit litryn_publishing_edge_capacity(const litryn_publishing_frame *f,
                                                                 litryn_layout_unit height)
{
    return f->grow ? LITRYN_PUBLISHING_GROW_MOST : height;
}

struct litryn_publishing_flow_column;

/* Where composition set a text. */
typedef struct litryn_publishing_flow_plan
{
    /* A line's place: read as the flow is built, and for as long as its lines are
     * (litryn_publishing_flow_rebind). From a line of the text to the next the column does not
     * descend, so the lines no column holds are its last; a footnote's line has the area its number
     * is in, where every line of the text has a place, else none. */
    litryn_publishing_flow_position (*position_at)(const void *user, size_t line);
    /* Optional, read as the flow is built: where the table's row that a line of the text is in, or
     * the paragraph shorter than its drop cap that it is the last of, ends below its column's top,
     * which the lines do not tell (a row's cells' insets, its least height and the footer rows
     * repeated below it; the cap's lines past its own); zero for a line in neither. */
    litryn_layout_unit (*ends_at)(const void *user, size_t line);
    /* Optional, read as the flow is built: the column edge a line of the text goes to. Composition
     * set an object of one where it is written, in the column of the line after it, so the column
     * holds both. Each run of its lines of one edge goes there, in order from the top down or up
     * from the foot, with the space its last paragraph has below it, cut to what composition left
     * there; the column's other lines go down by what the runs after them take at the top and up by
     * what those before them take at the foot, so they keep their order and distances. */
    litryn_publishing_flow_edge (*edge_at)(const void *user, size_t line);
    const void *user;
    /* Optional, with edge_at: whether nothing narrows a column's lines from `top` below its top
     * for `height`, no text wrap and no shape. Composition broke each line for the room it had
     * where it was set, so what such an object moves has to be clear there and where it goes, and
     * a line it moves along the column all the way between: one goes past nothing the text was set
     * around. A column clear from top to foot is asked once. */
    litryn_result (*clear_at)(const void *mover, size_t column, litryn_layout_unit top,
                              litryn_layout_unit height, bool *clear);
    /* Optional, read as the flow is built, its user `mover`: whether the lines of a frame whose
     * `vertical-align` is not top can be moved from where composition set them, the frame's columns
     * the thread's [from, end). Where they cannot, as with an object at a column's edge, they stay,
     * and those columns' `vertical_align` is top. */
    litryn_result (*may_move)(const void *mover,
                              const struct litryn_publishing_flow_column *columns, size_t from,
                              size_t end, bool *may);
    const void *mover;
    size_t line_count, text_lines; /* The footnotes' lines come after the text's. */
    /* With spans (`span`), the regions composition made, which are the thread's columns: in
     * thread order, each frame's bands from its top down. Else NULL. */
    const litryn_publishing_flow_region *regions;
    size_t region_count;
    litryn_publishing_flow_balance balance;
    /* With footnotes, the areas, ascending by column. Each is a column of its own after the
     * thread's: at its column's foot, note_measure wide from its left, note_gap and then the area's
     * height high. */
    const litryn_publishing_flow_area *areas;
    size_t area_count;
    litryn_layout_unit note_gap, note_measure;
    bool lanes; /* A line may be set in a stretch of its column. */
} litryn_publishing_flow_plan;

typedef struct litryn_publishing_flow_result litryn_publishing_flow_result;

typedef struct litryn_publishing_flow_request
{
    const litryn_publishing *publishing;
    size_t story;
    const litryn_line_geometry *geometry;
    const litryn_publishing_flow_plan *plan; /* Its arrays are borrowed during build. */
    /* Optional, read during build alone, and only what it holds itself: the last flow of the same
     * story, and the runs of its lines and of these (in order and apart) outside which every line
     * stands where composition had it then, in its column or, as a footnote's, in its place among
     * the notes' lines. */
    const litryn_publishing_flow_result *previous;
    const litryn_edit_index *changed;
} litryn_publishing_flow_request;

typedef struct litryn_publishing_flow_column
{
    litryn_publishing_column_box box;
    litryn_publishing_flow_region region; /* With spans, the region it is; else zero. */
    /* The lines it holds. Each column's begin where those of the one before it end. */
    size_t first_line, line_count;
    /* A thread column's footnote area and the gap above it, which its text does not reach; and an
     * area's thread column plus one, else zero. */
    litryn_layout_unit reserve;
    size_t area_of;
    /* A path frame's column: its path's chords in the result's own list
     * (litryn_publishing_flow_view.chords) and its reach (litryn_publishing_frame_path); else
     * chord_count zero. It holds one line, at its top; glyph geometry bends it onto the path. */
    size_t chord_first, chord_count;
    litryn_publishing_path path;
    /* Its frame's `vertical-align` (litryn_publishing_vertical_align), top where its lines cannot
     * be moved (litryn_publishing_flow_plan.may_move), zero for an area; where composition ended
     * an aligned one below its last line (litryn_publishing_flow_plan.ends_at); and how far down
     * alignment, or objects at its edges, moved its lines, in the result's own list. */
    unsigned char vertical_align;
    litryn_layout_unit ends;
    size_t move_first, move_count;
} litryn_publishing_flow_column;

typedef struct litryn_publishing_flow_line
{
    size_t input_line, column; /* SIZE_MAX column means no column holds it; no geometry. */
    litryn_layout_unit block_start, baseline, block_end; /* Absolute page coordinates. */
    /* The box it is set in: its column's, or the stretch of it a wrap, a shaped frame or its lane
     * leaves it; a lane's from the top to the foot of its paragraph's lines in that column. Down to
     * the line's own end where that is lower (a list's marker's to the end of the line it marks): a
     * line no column holds runs over the foot of the one it is set in. */
    litryn_layout_unit left, top, right, bottom;
    bool lane;
} litryn_publishing_flow_line;

typedef struct litryn_publishing_flow_view
{
    const litryn_publishing *publishing;
    const litryn_line_geometry *geometry;
    size_t story;
    const litryn_publishing_flow_column *columns; /* The thread's, then its footnote areas. */
    size_t column_count;
    size_t line_count, placed_lines; /* The first placed_lines lines stand in the columns. */
    const litryn_path_chord *chords; /* Path frames' (litryn_publishing_flow_column.chord_*). */
    size_t chord_count;
    bool overset; /* Lines remain that no column holds. */
    /* The story's auto-size frame's measured text area (`grow`): from its column's top to the
     * lowest end of its lines and rows, before vertical alignment moves them, and its footnote area
     * and gap; zero when it holds no line, -1 when no frame of the story grows. */
    litryn_layout_unit grown;
    /* The lines that do not stand where they stood in the previous flow, as runs of its lines and
     * of these, in order and apart: every line outside them is that flow's in the same place of the
     * same column, or of that column's footnote area whatever its number, its own number moved by
     * the growth of the runs before it. One run of every line without a previous flow (`followed`
     * false). */
    litryn_edit_index line_changes;
    bool followed;
    size_t sought;  /* Columns whose lines were found by reading where composition set them. */
    bool realigned; /* Lines may stand elsewhere than where composition first set them. */
    /* The first line of an object that cannot go to its column's top or foot, a line it moves not
     * being clear (litryn_publishing_flow_plan.clear_at), or SIZE_MAX: these are then no places to
     * set the lines at. */
    size_t barred;
    bool unmoved; /* Some frame's stand at its top for all its `vertical-align` (may_move). */
    bool lanes;   /* A line may be set in a box that is not its column's. */
} litryn_publishing_flow_view;

/* Borrows the graph and the line geometry; destroy it before both. The columns follow the thread,
 * then ascending column ordinal; page order and paint order do not decide it. No callbacks but the
 * plan's. What the plan says of columns and lines is held to the ones there are, and a line it
 * gives no column is told as overset, never left out; every failure leaves *out as it was. */
litryn_result litryn_publishing_flow_build(litryn_allocator, const litryn_publishing_flow_request *,
                                           litryn_publishing_flow_result **);
void litryn_publishing_flow_destroy(litryn_publishing_flow_result *);
/* Whether two flows of one plan have the same columns holding the same lines, moved alike: the
 * oracle of a flow built with a previous one. */
bool litryn_publishing_flow_equal(const litryn_publishing_flow_result *,
                                  const litryn_publishing_flow_result *);
/* The flow read from `publishing`, a graph made from the same source as the one it was built
 * from (the same content, so the same pages, frames and columns), which it now borrows instead, and
 * its plan's positions through `user`; NULL for either keeps it. */
void litryn_publishing_flow_rebind(litryn_publishing_flow_result *, const litryn_publishing *,
                                   const void *user);
litryn_result litryn_publishing_flow_get(const litryn_publishing_flow_result *,
                                         litryn_publishing_flow_view *);

/* Reads a flow's lines by number, each where its plan put it, as high as it is measured. In
 * constant time while reading in order. Set up in place and not copied; valid while the flow and
 * what it borrows are. */
typedef struct litryn_publishing_flow_lines
{
    const litryn_publishing_flow_result *flow;
    litryn_line_geometry_reader read;
} litryn_publishing_flow_lines;

litryn_result litryn_publishing_flow_read(const litryn_publishing_flow_result *,
                                          litryn_publishing_flow_lines *);
/* Line i, below the view's line_count. */
litryn_result litryn_publishing_flow_line_at(litryn_publishing_flow_lines *, size_t i,
                                             litryn_publishing_flow_line *out);
/* The column that holds line i, or SIZE_MAX. */
size_t litryn_publishing_flow_column_of(const litryn_publishing_flow_result *, size_t i);
#endif
