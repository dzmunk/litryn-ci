#ifndef LITRYN_NATIVE_EDIT_H
#define LITRYN_NATIVE_EDIT_H
#include "native_inspection.h"
#include "page_line_boxes.h"

/* Read-only native caret geometry. No source positions, font tokens or authority.
 * Text stops 2*cell and 2*cell+1 are its visual left/right edges (litryn_native_edit_has_stop
 * says which a cell has). A persistent
 * empty Paragraph has only stop 2*cell, at the origin native layout gave its line; its cell's
 * right is the column/body right, all of whose box takes clicks; its other slot is invalid. */
typedef struct litryn_native_edit litryn_native_edit;

typedef enum litryn_native_edit_cell_kind
{
    LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
    LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH,
    LITRYN_NATIVE_EDIT_VACANT_GAP,
    /* Authored hard-break coverage only (a line feed, or a line or paragraph separator the text
     * holds); no geometry or interaction authority. */
    LITRYN_NATIVE_EDIT_SOURCE_BREAK,
    /* A composed empty hard line within a Text target; only its even stop exists. */
    LITRYN_NATIVE_EDIT_HARDLINE
} litryn_native_edit_cell_kind;

typedef enum litryn_native_word_edge
{
    LITRYN_NATIVE_WORD_NONE,
    LITRYN_NATIVE_WORD_START,
    LITRYN_NATIVE_WORD_END,
    LITRYN_NATIVE_WORD_BOTH
} litryn_native_word_edge;

/* A text cell's sentence and paragraph edges (litryn_native_edit_cell.units): a sentence boundary
 * (UAX29, over its paragraph's text) at its logical start or end, and whether it starts or ends its
 * paragraph's text. Selection by sentence and paragraph reads them (litryn_native_edit_unit). */
enum
{
    LITRYN_NATIVE_SENTENCE_BEFORE = 1,
    LITRYN_NATIVE_SENTENCE_AFTER = 2,
    LITRYN_NATIVE_PARAGRAPH_BEFORE = 4,
    LITRYN_NATIVE_PARAGRAPH_AFTER = 8
};

/* How a turned cell stands (litryn_glyph_turn): its unturned point
 * (x, y) stands on the page at place + axes(x - anchor x, y - anchor y) (litryn_turn_point). A
 * turned cell keeps its unturned geometry, so ranges, adjacency and movement read it as an upright
 * cell's; points, caret ends and highlights go through its bend. */
typedef struct litryn_native_edit_bend
{
    litryn_i64 axes[4], place[2], anchor[2];
} litryn_native_edit_bend;

typedef struct litryn_native_edit_cell
{
    size_t target, cluster, start; /* cluster SIZE_MAX: none. */
    size_t navigation_group; /* Opaque current-frame movement partition, not range authority. */
    litryn_i64 left, top, right, bottom;
    /* 32-bit, a representation width like the display's: capture refuses past it. */
    litryn_u32 page, line, length;
    litryn_native_edit_cell_kind kind;
    litryn_native_word_edge logical_before_word, logical_after_word;
    unsigned char units;  /* LITRYN_NATIVE_SENTENCE_* and LITRYN_NATIVE_PARAGRAPH_* bits. */
    bool rtl, suppressed; /* Suppressed source interval bridges ranges, has no stops/paint. */
    bool singleton_right; /* GAP only; never an RTL flag. */
    bool bent; /* A turned text cell: its bend is the descriptors' (or its chunk's) entry. */
    /* Inline maths broken across lines (LANGUAGE "Maths"): its pieces on a line it starts or
     * continues on, standing for the whole object (start and length its own cell's, on the line
     * where it ends, after it in target order): a range holding the object paints it and a point
     * on it lands before or after the object as on that cell (nowhere when that cell is not held);
     * it takes no part in a range's cover or the logical order and has no word edges. Its one
     * stop is the formula's start, on the continuation of the line it starts on (`opening`, its
     * left edge); its own cell is then one-sided (`continued`): only its end stop, so a caret
     * before the formula stands where the formula starts, never at the start of the line it
     * ends on. */
    bool continuation;
    bool continued; /* Not a continuation: its start stop is its opening continuation's. */
    bool opening;   /* A continuation: it holds its formula's start stop. */
    /* A grapheme shaped as several clusters (a base's second mark shaped apart, a mark after a
     * space) or lying in two texts or more (a combining mark opening a span after its base,
     * EDITING "Unicode boundaries") is one caret unit: a cell per cluster and text, side by side in
     * the cells' order on one line, each piece's start where the one before ends. No stop stands
     * inside it: the piece before a junction has no logical-end stop (`joined_after`), the piece
     * after it no logical-start stop (`joined_before`), and neither has a word edge there. A
     * cluster of several graphemes or texts gives each a cell, sharing the cluster, each with its
     * part of the cluster's box (litryn_cluster_cut). */
    bool joined_before, joined_after;
    /* A text or inline object's cell starting its paragraph: the place before it is the
     * paragraph's start, never the end of the one before, whose last cell ends at the same
     * logical offset (nothing stands between paragraphs, or a table's cells, in it). */
    bool paragraph_start;
} litryn_native_edit_cell;

/* Whether a cell has its left (`right` false) or right stop. */
static inline bool litryn_native_edit_has_stop(const litryn_native_edit_cell *c, bool right)
{
    if (c->suppressed)
    {
        return false;
    }
    if (c->continuation)
    {
        return c->opening && right == c->rtl;
    }
    if (c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
    {
        const bool end = right != c->rtl; /* Its logical end. */
        return end ? !c->joined_after : !c->continued && !c->joined_before;
    }
    return right == c->singleton_right;
}

typedef struct litryn_native_edit_descriptors
{
    litryn_inspection_identity identity;
    size_t targets, pages, lines, clusters;
    const litryn_native_edit_cell *cells;
    size_t count;
    const litryn_page_box *page_boxes;
    bool framed;
    /* When framed, the lines' boxes: `rows` (page_line_boxes.h), which the index holds, or else
     * `line_boxes`, exactly lines entries, made into its own. */
    const litryn_line_box *line_boxes;
    /* Per cell, its bend where it is bent (litryn_native_edit_cell.bent), unread elsewhere; NULL
     * when no cell is bent. Copied into the chunks. */
    const litryn_native_edit_bend *bends;
    const litryn_page_rows *rows;
} litryn_native_edit_descriptors;

/* What an editing index holds, without its cells: they are kept in page chunks
 * (litryn_native_edit_segment) and read through litryn_native_edit_read_cell, a segment or a
 * litryn_native_edit_reader. */
typedef struct litryn_native_edit_view
{
    litryn_inspection_identity identity;
    size_t targets, pages, lines, clusters;
    size_t count;
    const litryn_page_box *page_boxes;
    bool framed;
    /* When framed: its pages' lines and their boxes, which the index holds; else NULL. */
    const litryn_page_rows *rows;
    size_t segment_count;
    size_t bent; /* Its turned cells (litryn_native_edit_cell.bent). */
    /* Its blank-paragraph and hard-line cells, and its vacant gaps, counted as it is built. */
    size_t blanks, gaps;
    /* The cells read and checked one by one when it was made; the others were in segments
     * proved by their extents (litryn_native_edit_assemble_pages). */
    size_t checked_cells;
    /* The page entries its making's line box lookups read past (litryn_page_rows_box). */
    size_t box_walks;
} litryn_native_edit_view;

/* A run of consecutive cells on one page, relative to that page (PUBLISHING
 * "Proportionate updates"): immutable once built, freed with its last reference. Target, line,
 * cluster, start and navigation group are relative to the segment's bases, in 32 bits, a
 * representation width the chunk refuses past. */
typedef struct litryn_native_edit_chunk litryn_native_edit_chunk;

/* A cell's top and bottom. A chunk keeps one for each of its lines, the first of its cells' there;
 * a cell whose own differ keeps them apart (LITRYN_NATIVE_EDIT_OWN_BAND). */
typedef struct litryn_native_edit_band
{
    litryn_i64 top, bottom;
} litryn_native_edit_band;

/* A cell holding its own band: its number in its chunk, and the band. */
typedef struct litryn_native_edit_own_band
{
    litryn_native_edit_band band;
    size_t cell;
} litryn_native_edit_own_band;

#define LITRYN_NATIVE_EDIT_CONTINUATION 16u
#define LITRYN_NATIVE_EDIT_OWN_BAND 8192u

typedef struct litryn_native_edit_chunk_cell
{
    litryn_i64 left, right; /* Its top and bottom: its band (litryn_native_edit_segment_band). */
    litryn_u32 target, line, cluster, start, length,
        navigation_group; /* cluster UINT32_MAX: none. */
    /* flags: rtl 1, suppressed 2, singleton_right 4, bent 8, LITRYN_NATIVE_EDIT_CONTINUATION,
     * continued 32, opening 64, joined_before 128, joined_after 256, the cell's units from 512 up
     * (four bits), LITRYN_NATIVE_EDIT_OWN_BAND and paragraph_start 16384. */
    litryn_u16 flags;
    unsigned char kind, logical_before_word, logical_after_word;
} litryn_native_edit_chunk_cell;

/* What a run of a chunk's cells holds, every number relative to its segment's bases: its
 * smallest and largest line, target, group and start, its first and last text clusters
 * (has_clusters), the top of its highest and the bottom of its lowest cell that stands on its line
 * (not bent or suppressed: has_box), its word edges, blank-paragraph and hard-line cells, vacant
 * gaps and bent cells. Read by an index assembled from chunks without reading their cells. */
typedef struct litryn_native_edit_extent
{
    size_t min_line, max_line, min_target, max_target, min_group, max_group, min_start, max_start;
    size_t first_cluster, last_cluster;
    size_t words, blanks, gaps, bent;
    litryn_i64 top, bottom;
    bool has_clusters, has_box;
} litryn_native_edit_extent;

/* Where one chunk, or a run of its cells, stands in an index: its page, the number of its first
 * cell, its bases and the offsets its positions are moved by. A segment is a whole chunk or, for
 * lines moved from another page, the run of a chunk's cells on some of its lines
 * (litryn_native_edit_segment_range). */
typedef struct litryn_native_edit_segment
{
    const litryn_native_edit_chunk *chunk;
    const litryn_native_edit_chunk_cell *cells;
    const litryn_native_edit_bend *bends; /* Per cell where any is bent; else NULL. */
    size_t count;
    size_t page, first_cell;
    size_t target, line, cluster, start, navigation_group;
    litryn_i64 x, y;
    litryn_native_edit_extent extent;
    /* Its chunk's bands: one for each line a cell names, and the cells holding their own (own,
     * by their number in the chunk); chunk_first is the number of `cells[0]` there. */
    const litryn_native_edit_band *bands;
    const litryn_native_edit_own_band *own;
    size_t own_count, chunk_first;
} litryn_native_edit_segment;

/* Cell i of a segment's top and bottom, relative to its page as the chunk holds them. */
static inline litryn_native_edit_band
litryn_native_edit_segment_band(const litryn_native_edit_segment *s, size_t i)
{
    const litryn_native_edit_chunk_cell *c = &s->cells[i];
    if (!(c->flags & LITRYN_NATIVE_EDIT_OWN_BAND))
    {
        return s->bands[c->line];
    }
    const size_t at = s->chunk_first + i;
    size_t lo = 0;
    size_t hi = s->own_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (s->own[mid].cell <= at)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return s->own[lo].band;
}

/* Cell i of a segment with every number made global. Inline: a caller reading two fields of it
 * pays for two. */
static inline litryn_native_edit_cell
litryn_native_edit_segment_cell(const litryn_native_edit_segment *s, size_t i)
{
    const litryn_native_edit_chunk_cell *c = &s->cells[i];
    const litryn_native_edit_band band = litryn_native_edit_segment_band(s, i);
    /* Each sum is a number the chunk was built from, so each fits its field again. */
    return (litryn_native_edit_cell){
        .target = s->target + c->target,
        .cluster = c->cluster == UINT32_MAX ? SIZE_MAX : s->cluster + c->cluster,
        .start = s->start + c->start,
        .navigation_group = s->navigation_group + c->navigation_group,
        .left = c->left + s->x,
        .top = band.top + s->y,
        .right = c->right + s->x,
        .bottom = band.bottom + s->y,
        .page = (litryn_u32)s->page,
        .line = (litryn_u32)(s->line + c->line),
        .length = c->length,
        .kind = (litryn_native_edit_cell_kind)c->kind,
        .logical_before_word = (litryn_native_word_edge)c->logical_before_word,
        .logical_after_word = (litryn_native_word_edge)c->logical_after_word,
        .rtl = (c->flags & 1u) != 0,
        .suppressed = (c->flags & 2u) != 0,
        .singleton_right = (c->flags & 4u) != 0,
        .bent = (c->flags & 8u) != 0,
        .continuation = (c->flags & LITRYN_NATIVE_EDIT_CONTINUATION) != 0,
        .continued = (c->flags & 32u) != 0,
        .opening = (c->flags & 64u) != 0,
        .joined_before = (c->flags & 128u) != 0,
        .joined_after = (c->flags & 256u) != 0,
        .paragraph_start = (c->flags & 16384u) != 0,
        .units = (unsigned char)((c->flags >> 9) & 15u)};
}

typedef struct litryn_native_edit_limits
{
    size_t targets, stops, records, storage_bytes, visits, regions, construction_visits,
        blank_cells, singleton_stops, gap_cells;
    /* For a host that moves carets elsewhere (the native worker: the inspection module moves
     * them from the packet): the arrow and word movement indexes are not built, and move and
     * word_move refuse. Locating, ranges, adjacency and stops answer as with them. */
    bool without_movement;
    /* For a host that hit-tests elsewhere (the native worker: the inspection module answers
     * points from the packet): the bounding tree, a box for every 16 cells and as many above
     * them, is not built, and point and frame_point refuse. */
    bool without_points;
} litryn_native_edit_limits;

typedef struct litryn_native_edit_stop
{
    size_t target, page, line, cluster, logical, id;
    litryn_i64 x, top, bottom;
    bool after; /* logical end, independently of visual left/right */
} litryn_native_edit_stop;

typedef enum litryn_native_edit_outcome
{
    LITRYN_NATIVE_EDIT_NONE,
    LITRYN_NATIVE_EDIT_CARET,
    LITRYN_NATIVE_EDIT_AMBIGUOUS
} litryn_native_edit_outcome;

typedef struct litryn_native_edit_hit
{
    litryn_native_edit_outcome outcome;
    litryn_native_edit_stop stop;
    size_t visits;
} litryn_native_edit_hit;

litryn_result litryn_native_edit_create(litryn_allocator, const litryn_native_edit_descriptors *,
                                        litryn_native_edit_limits, litryn_native_edit **);
/* Builds the point index, the movement indexes, or both, when the index was made without them
 * (litryn_native_edit_limits.without_points, without_movement) and they are not yet built: they
 * hold what construction would have built, and point, frame_point, move and word_move then answer
 * as they would have. Admission is unchanged: every check is made at construction. A refusal
 * (storage, allocation) leaves that index unbuilt and every other answer as before. */
litryn_result litryn_native_edit_prepare(litryn_native_edit *, bool points, bool movement);
/* The end of the cells from cell i on that one chunk holds: those of one page and, with `rows`
 * (its lines), on lines of one flow (litryn_line_run.flow), whose numbers move together. */
size_t litryn_native_edit_chunk_end(const litryn_page_rows *rows,
                                    const litryn_native_edit_cell *cells, size_t i, size_t count);
/* litryn_native_edit_create that takes the descriptors' cells instead of copying them: they were
 * allocated with the allocator for cell_capacity cells (at least count). On success the index
 * owns and frees them; on any failure the caller still does. */
litryn_result litryn_native_edit_adopt(litryn_allocator, const litryn_native_edit_descriptors *,
                                       size_t cell_capacity, litryn_native_edit_limits,
                                       litryn_native_edit **);
void litryn_native_edit_destroy(litryn_native_edit *);
/* Frees the query index and keeps the descriptors: get and stop_get still answer, every other
 * query refuses. A story's capture inside a publication needs no more once the publication's
 * own index, built from these cells, answers its queries. Idempotent. */
void litryn_native_edit_release_queries(litryn_native_edit *);
bool litryn_native_edit_queries_released(const litryn_native_edit *);
/* Retained project storage; provider/browser memory is outside this owner. */
size_t litryn_native_edit_storage(const litryn_native_edit *);
/* Conservative reservation for validation, sorting and index construction. */
size_t litryn_native_edit_construction(const litryn_native_edit *);
/* litryn_native_edit_adopt that keeps given chunks instead of building its own: the segments
 * stand for the descriptors' cells in order, each exactly, one page each. They are compared with
 * the cells unless `proved`: the caller made, matched or placed each from these very cells
 * (litryn_native_edit_chunk_build, _matches, _place). On success the index holds its own
 * reference on each chunk and frees the adopted cells; on failure the caller still owns the
 * cells, and its chunk references are untouched either way. */
litryn_result litryn_native_edit_assemble(litryn_allocator, const litryn_native_edit_descriptors *,
                                          size_t cell_capacity, const litryn_native_edit_segment *,
                                          size_t segment_count, bool proved,
                                          litryn_native_edit_limits, litryn_native_edit **);
/* An index assembled from page chunks without the cells beside them, for a host that needs
 * neither movement nor points (both limits set). descriptors.cells is unused; count is every
 * segment's cells. Segments are in cell order, pages not decreasing. from[k] names the segment of
 * index sources[k] that segment k is, or a range of (its chunk's cells, placed on this index's
 * page with its bases and offsets): such cells were checked when that index was made, so only
 * the page box, line boxes and bounds are checked again, by extent, and the first and last cells
 * against the segments beside it. A line box must have moved with the cells or hold their height.
 * A null source (or from SIZE_MAX) names a chunk made from cells just now, which are read and
 * checked like any, as is a segment the extents do not prove. The orders by target and by group
 * are put together of the segments' runs (native_edit_order.h). The index holds its own reference
 * on each chunk. */
litryn_result litryn_native_edit_assemble_pages(litryn_allocator,
                                                const litryn_native_edit_descriptors *,
                                                const litryn_native_edit_segment *,
                                                const litryn_native_edit *const *sources,
                                                const size_t *from, size_t segment_count,
                                                litryn_native_edit_limits, litryn_native_edit **);

/* Cells [first, end) of segment g as a segment of their own: the same chunk, bases and offsets,
 * its extent theirs (one read of each). A zeroed segment when the range is empty or past g. */
litryn_native_edit_segment litryn_native_edit_segment_range(const litryn_native_edit_segment *g,
                                                            size_t first, size_t end);
/* Whether g holds a cell of a target in [low, high], found by halving in each of its chunk's runs:
 * no cell is read one by one. */
bool litryn_native_edit_segment_holds(const litryn_native_edit_segment *g, size_t low, size_t high);
/* The first cell of g, from cell `first` on, on line `line` or a later one, g's cells being in line
 * order; its count for none. */
size_t litryn_native_edit_segment_before(const litryn_native_edit_segment *g, size_t first,
                                         size_t line);
/* The line whose cells start at cell `at` of g, when g's chunk keeps a line table, a line starts
 * there and its cells lie within g: their end (relative to g) and the kinds they hold (bit
 * 1 << kind). False otherwise, nothing written. */
bool litryn_native_edit_segment_line_run(const litryn_native_edit_segment *g, size_t at,
                                         size_t *end, unsigned *kinds);

/* Likewise, what the line's cells span, every number global: their end (relative to g), bent
 * cells, the bounds of all of them, and their smallest cluster (has_cluster: some has one),
 * target, navigation group and logical start. */
typedef struct litryn_native_edit_line_measure
{
    size_t end, bends;
    litryn_i64 left, top, right, bottom;
    size_t min_cluster, min_target, min_group, min_start;
    bool has_cluster;
    litryn_u64 name; /* litryn_record_line_name; zero for none. */
} litryn_native_edit_line_measure;

bool litryn_native_edit_segment_line_measure(const litryn_native_edit_segment *g, size_t at,
                                             litryn_native_edit_line_measure *out);
/* Segment b joined to segment a when b's cells follow a's in their chunk and both stand alike
 * (page, bases, offsets): a then holds both, its extent theirs. False, a unchanged, otherwise. */
bool litryn_native_edit_segment_join(litryn_native_edit_segment *a,
                                     const litryn_native_edit_segment *b);
/* Cells of one page as a new chunk with one reference, the caller's; first_cell is zero. bends is
 * per cell (read where a cell is bent), NULL when none is. */
litryn_result litryn_native_edit_chunk_build(litryn_allocator, const litryn_native_edit_cell *,
                                             const litryn_native_edit_bend *bends, size_t count,
                                             litryn_native_edit_segment *);
/* A chunk just built, which nothing else holds, takes numbers from the session's counter: its own,
 * and with it a name for each of its lines (litryn_record_line_name), `kept` those of the lines
 * copied. Without a counter it stays as it is, unnumbered. */
litryn_result litryn_native_edit_chunk_number(const litryn_native_edit_chunk *, litryn_record_ids *,
                                              const litryn_record_kept *kept, size_t count);
/* The number of the chunk segment g's cells are of, zero for none, and which of the chunk's its
 * first one is. */
litryn_u64 litryn_native_edit_segment_place(const litryn_native_edit_segment *g, size_t *first);
/* Chunk g (another index's) placed with the bases these cells of one page give (first_cell
 * zero), when the caller knows they are g's cells moved by those bases (copied from it and not
 * changed since): no cell is compared. False when they are not one page or not g's count. */
bool litryn_native_edit_chunk_place(const litryn_native_edit_segment *g,
                                    const litryn_native_edit_cell *cells, size_t count,
                                    litryn_native_edit_segment *out);
/* Whether chunk g (another index's) stands exactly for these cells of one page; if so, out is g
 * placed with the bases these cells give (first_cell zero). Never for bent cells, whose lines are
 * built again each time. */
bool litryn_native_edit_chunk_matches(const litryn_native_edit_segment *g,
                                      const litryn_native_edit_cell *, size_t count,
                                      litryn_native_edit_segment *out);
void litryn_native_edit_chunk_release(const litryn_native_edit_chunk *);

/* The box of line `line` of a framed index, in its rows (page_line_boxes.h). *page is a hint: the
 * page read last, or any number; it is set to the line's page, so reading lines in order finds
 * each in constant time. */
litryn_result litryn_native_edit_line_box(const litryn_native_edit *, size_t line, size_t *page,
                                          litryn_line_box *);
litryn_result litryn_native_edit_get(const litryn_native_edit *, litryn_native_edit_view *);
/* Cell i and segment k, as the view numbers them. */
litryn_result litryn_native_edit_read_cell(const litryn_native_edit *, size_t i,
                                           litryn_native_edit_cell *);
litryn_result litryn_native_edit_segment_get(const litryn_native_edit *, size_t k,
                                             litryn_native_edit_segment *);
/* Page `page`'s cells, [*first, *first + *count) (none: a count of zero), found by halving over
 * the segments, which stand in cell order with their pages not decreasing; *visited (optional)
 * adds the segments read. */
void litryn_native_edit_page_cells(const litryn_native_edit *, size_t page, size_t *first,
                                   size_t *count, size_t *visited);

/* Reads cells in any order, in constant time while the order is the index's: it keeps the segment
 * of the last read. Zero-initialize, then set index. */
typedef struct litryn_native_edit_reader
{
    const litryn_native_edit *index;
    /* Filled on the first read (litryn_native_edit_reader_seek): the index's segments. */
    const litryn_native_edit_segment *segments;
    size_t segment_count, count;
    const litryn_native_edit_segment *current; /* The last read's segment. */
    bool bound;
} litryn_native_edit_reader;

/* Points the reader at the segment holding cell i, binding it to its index first; refuses an
 * index past the index's cells. */
litryn_result litryn_native_edit_reader_seek(litryn_native_edit_reader *, size_t i);

static inline litryn_result litryn_native_edit_read(litryn_native_edit_reader *r, size_t i,
                                                    litryn_native_edit_cell *out)
{
    const litryn_native_edit_segment *g = r->current;
    if (!g || i < g->first_cell || i - g->first_cell >= g->count)
    {
        const litryn_result s = litryn_native_edit_reader_seek(r, i);
        if (s != LITRYN_OK)
        {
            return s;
        }
        g = r->current;
    }
    *out = litryn_native_edit_segment_cell(g, i - g->first_cell);
    return LITRYN_OK;
}

litryn_result litryn_native_edit_stop_get(const litryn_native_edit *, litryn_inspection_identity,
                                          size_t, litryn_native_edit_stop *);
/* Cell i's bend (litryn_native_edit_bend); INVALID_ARGUMENT for a cell that is not bent. */
litryn_result litryn_native_edit_bend_get(const litryn_native_edit *, size_t cell,
                                          litryn_native_edit_bend *);
/* Where a stop's caret stands on the page: its two ends, (x, top) and (x, bottom) through its
 * cell's bend where it is bent, else as they are. out: x0, y0, x1, y1. */
litryn_result litryn_native_edit_stop_ends(const litryn_native_edit *, litryn_inspection_identity,
                                           size_t stop, litryn_i64 out[4]);
/* A cell's highlight on the page: its corners (left, top), (right, top), (right, bottom),
 * (left, bottom), each through its bend where it is bent. out: x, y of each in turn. */
litryn_result litryn_native_edit_cell_corners(const litryn_native_edit *, size_t cell,
                                              litryn_i64 out[8]);
/* Caller must first obtain TARGET from component inspection's complete region union.
 * target is that checked result. This query never infers authority from proximity. Among one
 * graph frame's lines, at a point in its local coordinates (another frame's cells neither answer
 * it nor make it ambiguous), or among all of them (SIZE_MAX). */
litryn_result litryn_native_edit_frame_point(const litryn_native_edit *, litryn_inspection_identity,
                                             size_t target, size_t frame, size_t page, litryn_i64 x,
                                             litryn_i64 y, litryn_native_edit_hit *);
/* The cells between two stops, by number in logical order, possibly visually disconnected, of a
 * range that stands (litryn_native_edit_range_stands). All output remains unchanged on failure;
 * scratch may change and must not alias output. */
litryn_result litryn_native_edit_range(const litryn_native_edit *, litryn_inspection_identity,
                                       size_t anchor, size_t focus, litryn_inspection_scratch,
                                       size_t *, size_t capacity, size_t *count, size_t *work);
/* Whether a range may stand between two stops, INVALID_ARGUMENT where it may not. Two targets'
 * stops must be of texts or empty lines of one navigation group, at places of their own, with no
 * cell across either: the ends alone are read, in O(log n) visits however much lies between. One
 * target's must have its cells between them follow one another, each of them read. */
litryn_result litryn_native_edit_range_stands(const litryn_native_edit *,
                                              litryn_inspection_identity, size_t anchor,
                                              size_t focus, size_t *work);

typedef enum litryn_native_edit_direction
{
    LITRYN_NATIVE_EDIT_LEFT,
    LITRYN_NATIVE_EDIT_RIGHT,
    LITRYN_NATIVE_EDIT_UP,
    LITRYN_NATIVE_EDIT_DOWN
} litryn_native_edit_direction;

/* Native reading-line order with physical placement within each line, independent
 * of logical adjacency. Equal-x edges
 * retain producer order (including distinct affinities); vertical semantic ties
 * refuse. Same-target answers take precedence. A move stays in STOP's navigation group and passes
 * over the lines of any other that stand between; NONE where the group ends there, and from or to
 * a GAP. preferred_x is used only for UP/DOWN. No allocation or live owners. */
litryn_result litryn_native_edit_move(const litryn_native_edit *, litryn_inspection_identity,
                                      size_t stop, litryn_native_edit_direction,
                                      litryn_i64 preferred_x, litryn_native_edit_hit *);
/* Home and End: the first or last caret position of the line holding STOP, by the group index's
 * line records (every placement on one physical line within a navigation group: its Text's and
 * those of an inline picture or maths in it, whose targets are their own; a stretch of a row
 * beside a wrap and a turned cell's line are lines of their own). The first is the line's least
 * logical position, its start affinity preferred, the last its greatest, its end affinity
 * preferred, so End at a soft wrap stays on this line and Home never leaves it; a tie of distinct
 * placements takes the visually first for Home and the visually last for End. Logical, so a
 * right-to-left, turned or bent line needs no geometry. Its answer is CARET (STOP itself when it is
 * already there). No allocation. */
litryn_result litryn_native_edit_line_edge(const litryn_native_edit *, litryn_inspection_identity,
                                           size_t stop, bool end, litryn_native_edit_hit *);
/* Whether a cell is the space a soft wrap hangs at its line's end, or a tab that ends its line
 * (EDITING "Keyboard navigation"): a text cell of no width, the last of its line after another,
 * with a stop after it at the line's end. Reads cells only: no index. */
litryn_result litryn_native_edit_hanging(const litryn_native_edit *, size_t cell, bool *out);
/* The caret of a point right of the line whose nearest place there is STOP: after the space
 * hanging or the tab at the line's end when STOP is the right edge of the cell before it, else
 * STOP itself. No index. */
litryn_result litryn_native_edit_past_line_end(const litryn_native_edit *,
                                               litryn_inspection_identity, size_t stop,
                                               litryn_native_edit_hit *);
/* Test hook: the navigation index's bytes and records. */
size_t litryn_native_edit_navigation_storage(const litryn_native_edit *);
size_t litryn_native_edit_navigation_records(const litryn_native_edit *);

/* The stop a deletion from STOP spans to: past the next cluster of its text, or the one before,
 * stepping over suppressed cells (a source break), and past a grapheme's every piece
 * (litryn_native_edit_cell.joined_before), into the text holding its far end. From a text
 * cluster's stop, and backward from
 * an empty line's hard-line stop (never answering that stop itself); NONE elsewhere and at the
 * text's edge, where the planner decides. */
litryn_result litryn_native_edit_adjacent(const litryn_native_edit *, litryn_inspection_identity,
                                          size_t stop, bool next, litryn_native_edit_hit *);

/* The other representative of STOP's logical position: the stop there in the next target (or the
 * previous one) when that target's first (last) text cluster starts (ends) at it, as one
 * transparent boundary of two Text owners shows (EDITING "Inside fixed
 * formatting"). NONE otherwise. Whether the two targets share a paragraph is the caller's. */
litryn_result litryn_native_edit_beside(const litryn_native_edit *, litryn_inspection_identity,
                                        size_t stop, bool next, litryn_native_edit_hit *);

/* TARGET's cells: their places [*first, *end) in the order of the targets' cells, where each
 * target's stand together from its logical start to its end; and the index of the cell at PLACE. */
void litryn_native_edit_target_cells(const litryn_native_edit *, size_t target, size_t *first,
                                     size_t *end);
size_t litryn_native_edit_target_cell(const litryn_native_edit *, size_t place);
/* The navigation group of TARGET's cells, SIZE_MAX where it has none. */
size_t litryn_native_edit_target_group(const litryn_native_edit *, size_t target);
/* Whether stops A and B stand in one text, a navigation group. */
bool litryn_native_edit_same_text(const litryn_native_edit *, size_t a, size_t b);

/* Reading order of two stops of one story: by logical position, story-wide; at one position a
 * text's end comes before the next one's start, and the lines of empty paragraphs, which hold no
 * text between them, come in order. Negative when A comes first. */
int litryn_native_edit_stop_order(const litryn_native_edit_stop *a,
                                  const litryn_native_edit_stop *b);
/* The stop next to FROM in reading order, after it (`next`) or before it, among the targets
 * [first, end) of one story whose places rise with their numbers: its texts and objects, its empty
 * paragraphs or its gaps, each apart (litryn_forward_targets). FROM may be another target's. Of two
 * stops at one place the one of the least id; NONE where none stands on that side. O(log n + the
 * cells at that place) visits, no allocation. */
litryn_result litryn_native_edit_stop_beside(const litryn_native_edit *, litryn_inspection_identity,
                                             const litryn_native_edit_stop *from, size_t first,
                                             size_t end, bool next, litryn_native_edit_hit *);

typedef enum litryn_native_edit_word_direction
{
    LITRYN_NATIVE_EDIT_WORD_BACKWARD,
    LITRYN_NATIVE_EDIT_WORD_FORWARD
} litryn_native_edit_word_direction;

/* Logical word boundaries, never physical arrow order: the next word's end forward, the word's or
 * the one before's start backward, on through the Texts of one paragraph. With no word left there,
 * the paragraph's end (start); from that, the next paragraph's or cell's start, or the last word
 * of the one before, an empty line being a place of its own. In one Text the required
 * before/after affinity wins and remaining distinct placements are AMBIGUOUS. O(log W + ties) a
 * Text passed, zero allocation. No source/evaluated text retained. */
litryn_result litryn_native_edit_word_move(const litryn_native_edit *, litryn_inspection_identity,
                                           size_t, litryn_native_edit_word_direction,
                                           litryn_native_edit_hit *);

typedef enum litryn_native_edit_unit
{
    LITRYN_NATIVE_EDIT_UNIT_WORD,
    LITRYN_NATIVE_EDIT_UNIT_SENTENCE,
    LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH
} litryn_native_edit_unit;

/* The word, sentence or paragraph holding the text cell of STOP, as its logical start and end
 * stops (selection by double, Ctrl and triple click): a word is its target's run between word
 * edges (litryn_native_edit_cell.logical_before_word), so a word broken across lines or at a
 * discretionary hyphen is one, and a run of spaces between two words is one; a sentence or a
 * paragraph runs between its edges (units), across the targets of its paragraph (a `\strong` run
 * inside it), and begins and ends in words of STOP's navigation group, though another's may stand
 * in it. Both hits are CARET, or both NONE: at a stop of no text cell, or when an edge is not held
 * (its text was not classified). Generated text has no cells, so it is never part of one.
 * O(unit length + log n) visits, zero allocation. */
litryn_result litryn_native_edit_unit_range(const litryn_native_edit *, litryn_inspection_identity,
                                            size_t stop, litryn_native_edit_unit,
                                            litryn_native_edit_hit *start,
                                            litryn_native_edit_hit *end);
/* Ctrl+Home and Ctrl+End: the first (`end` false) or last caret position of the text holding STOP,
 * its navigation group's, an empty paragraph's or an empty line's too (Ctrl+A takes the text from
 * one to the other). O(log n + a line's placements) visits, no allocation. */
litryn_result litryn_native_edit_text_edge(const litryn_native_edit *, litryn_inspection_identity,
                                           size_t stop, bool end, litryn_native_edit_hit *);
/* Ctrl+Down and Ctrl+Up (selection extension included) in the text of STOP's navigation group:
 * forward, the start of the paragraph after STOP's, an empty one too, and in the last one the
 * text's end; backward, the start of STOP's own, or of the one before when STOP is at that start
 * already, NONE before the text's first. O(paragraph lengths + log n) visits, no allocation. */
litryn_result litryn_native_edit_paragraph_step(const litryn_native_edit *,
                                                litryn_inspection_identity, size_t stop,
                                                bool forward, litryn_native_edit_hit *);
/* The stop of TARGET at the logical position, its side the wanted one (`after`) where the position
 * has it; NONE where no caret stands there. O(log n + cells at the position) visits. */
litryn_result litryn_native_edit_target_place(const litryn_native_edit *,
                                              litryn_inspection_identity, size_t target,
                                              size_t logical, bool after, litryn_native_edit_hit *);
/* The stop of TARGET at text position LOGICAL after its character (`after`) or before it, on PAGE:
 * the same place in another index of the same text, whose cells are numbered apart (a publication
 * that held other pages pending). NONE when no such stop stands there. O(log n) visits and the
 * cells at that position. */
litryn_result litryn_native_edit_stop_find(const litryn_native_edit *, litryn_inspection_identity,
                                           size_t target, size_t logical, bool after, size_t page,
                                           litryn_native_edit_hit *);
/* Test hook: the word index's bytes and records. */
size_t litryn_native_edit_word_storage(const litryn_native_edit *);
size_t litryn_native_edit_word_records(const litryn_native_edit *);
#endif
