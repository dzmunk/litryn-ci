#ifndef LITRYN_PAGE_GEOMETRY_H
#define LITRYN_PAGE_GEOMETRY_H
#include "document_config.h"
#include "layout_unit.h"
#include "page_box.h"

/* Oracle: independently materialize six lengths for comparison with graph trim.
 * Outputs unchanged on error. The uniform prototype has zero consumed flow;
 * emitted page descriptors fill that fact from pagination, never from ink. */
litryn_result litryn_page_materialize(const litryn_page_spec *, litryn_page_box *);

/* Use the graph's resolved trim for a written or generated page. Bleed does
 * not alter text geometry; this is not a proof/export boundary. */
litryn_result litryn_publishing_page_materialize(const litryn_publishing_page *, litryn_page_box *);

typedef struct litryn_publishing_column_box
{
    size_t frame, page, column;
    litryn_layout_unit left, top, right, bottom; /* Absolute page coordinates. */
    unsigned char side; /* Its page's litryn_publishing_side: a side break reads it. */
} litryn_publishing_column_box;

/* Query a column from one immutable source-derived graph. Compute exact rational
 * boundaries before ties-even materialization, so repeated column widths do not
 * accumulate rounding drift. No Source access, allocation or interaction authority.
 * A positive exact column that collapses after rounding refuses; outputs unchanged.
 * A frame whose columns balance (`column-balance`) rounds the column width once, so its columns
 * share one measure; its right edges follow from its left ones.
 * Page/canvas translations are not applied here. */
litryn_result litryn_publishing_column_materialize(const litryn_publishing *, size_t frame,
                                                   size_t column, litryn_publishing_column_box *);
/* A region of a frame (`span`, LANGUAGE §4): `columns` of its columns from `first`, `measure`
 * wide from the first's left edge or, `from_right`, to the last's right edge, and from `top` below
 * their top, `extent` high. One column at its full height and its own width is the column's box;
 * a region beyond its columns, or of no extent, refuses. The one box text layout, pagination and
 * glyph geometry give a region. */
litryn_result litryn_publishing_region_materialize(const litryn_publishing *, size_t frame,
                                                   size_t first, size_t columns,
                                                   litryn_layout_unit measure, bool from_right,
                                                   litryn_layout_unit top,
                                                   litryn_layout_unit extent,
                                                   litryn_publishing_column_box *);

/* Text wrap (LANGUAGE §5, §12 "Wrap"): one block a wrap makes in a column,
 * in the column's coordinates (from its box's top left, y down): across [top, bottom) it blocks
 * [left, right): reaching one edge of the column or both, or, for `wrap-side: both`, only its
 * own box, leaving text a stretch on each side; `column` for `jump-column`: from its top the
 * column takes no more lines. */
typedef struct litryn_publishing_wrap_block
{
    litryn_layout_unit top, bottom, left, right;
    bool column;
} litryn_publishing_wrap_block;

/* Every block a wrap makes in column `column` of frame `frame`: *count of them, the first
 * `capacity` written to `out` (call with capacity zero to count them first). From
 * each drawn shape and image on the frame's page with a wrap, its box through its node's
 * world transform, and each group with one, the box around what its children show, never
 * reaching a frame inside it; each kept within the clips above it, axis-aligned, in the frame's
 * own coordinates (a frame in a group stands in its group's), grown by its gap (inside and
 * outside by the page's side),
 * and resolved to its side: `left` keeps the text left of it, `right` right of it, `largest` the
 * wider side (left on a tie), the spine's by the page's side, `jump` and `jump-column` the whole
 * width. None for a frame with `wrap-ignore: true`, or a wrap that misses the column. In page order
 * of the objects. */
litryn_result litryn_publishing_wraps(const litryn_publishing *, size_t frame, size_t column,
                                      litryn_publishing_wrap_block *out, size_t capacity,
                                      size_t *count);

/* The block a box with a wrap makes in column `column` of `frame`, standing on the same page in
 * frame `holder`, its box (left, top, right, bottom) in that frame's own coordinates: what
 * litryn_publishing_wraps gives there for an object written in text. *makes false for none. */
litryn_result litryn_publishing_wrap_box(const litryn_publishing *, size_t holder,
                                         const litryn_layout_unit box[4],
                                         const litryn_publishing_wrap *wrap, size_t frame,
                                         size_t column, litryn_publishing_wrap_block *out,
                                         bool *makes);

/* A box (left, top, right, bottom) in frame `frame`'s own coordinates as its page shows it: its
 * bounds there. */
litryn_result litryn_publishing_frame_box(const litryn_publishing *, size_t frame,
                                          const litryn_layout_unit box[4],
                                          litryn_layout_unit out[4]);

/* `wrap: outline`: one object's outline reaching a column, its rings
 * (rings[first, first + count)) in the frame's own coordinates, its gap (top, right, bottom,
 * left, inside and outside resolved by the page's side) and the side it keeps text on:
 * LITRYN_PUBLISHING_WRAP_LEFT, _RIGHT or _BOTH (largest and the spine's resolved once for the
 * object, as a block's). */
typedef struct litryn_publishing_wrap_outline
{
    size_t first, count;
    litryn_layout_unit gap[4];
    unsigned char keep;
} litryn_publishing_wrap_outline;

/* Every object with `wrap: outline` on the frame's page whose outline, grown by its gap, reaches
 * column `column` of `frame`: a drawn shape's outline, flattened in its own coordinates as
 * the boolean operations flatten it and each point mapped through its node's map, or a group's
 * shapes' together, then into the frame's coordinates; rings appended to `rings` (of
 * litryn_path_segment), records to `outlines` (of litryn_publishing_wrap_outline). None for a
 * frame litryn_publishing_wraps gives none, or a frame inside the object. */
litryn_result litryn_publishing_wrap_outlines(const litryn_publishing *, size_t frame,
                                              size_t column, litryn_vector *rings,
                                              litryn_vector *outlines);

/* A shaped frame's outline (LANGUAGE §5): its `shape:` flattened as the boolean
 * operations flatten (chords within 1/4096in on the 1/65536in grid, nonzero), with its origin
 * added: closed rings of straight edges in page coordinates, appended to `rings` (an initialised
 * vector of litryn_path_segment), and its inset, the distance its lines keep from the outline
 * above, at the right, below and at the left. INVALID_ARGUMENT for a frame with no shape; LIMIT
 * past the outline limits. */
litryn_result litryn_publishing_frame_outline(const litryn_publishing *, size_t frame,
                                              litryn_vector *rings, litryn_layout_unit inset[4]);

/* A path frame's column as text set off its path has it: to the foot of its page, where it starts
 * above that. Another frame's stays as it is. */
void litryn_publishing_column_straighten(const litryn_publishing *, litryn_publishing_column_box *);

/* A path frame's path, read from the model: its chords (litryn_path_chords) with its origin
 * added, in page coordinates, appended to `chords` (of litryn_path_chord), and its reach: where
 * its text starts and ends along the path, whether it reads backwards (path-side: bottom) and the
 * line that stands on it (`path-align`, litryn_publishing_path_align), how its letters stand
 * (`path-effect`) and the middle of its flattened extent (its chords' ends), which gravity turns
 * them to. INVALID_ARGUMENT for a frame with no path; LIMIT past the shape limits. */
typedef struct litryn_publishing_path
{
    int64_t start, end, length; /* Q31.32 inches along the path. */
    bool reversed;
    unsigned char align, effect; /* litryn_publishing_path_align, _effect. */
    int64_t centre[2]; /* Its chords' extent's left and top plus half its size, page Q31.32. */
} litryn_publishing_path;

litryn_result litryn_publishing_frame_path(const litryn_publishing *, size_t frame,
                                           litryn_vector *chords, litryn_publishing_path *out);

/* Where a step down a shaped frame's column goes when a line has no room: the next multiple of
 * this many Q31.32 inches below its top, counted from the column's top (1/64in). */
#define LITRYN_PUBLISHING_ROOM_STEP (INT64_C(1) << 26)

/* At most this many stretches a band: each is at least a quarter of its column wide. */
#define LITRYN_PUBLISHING_STRETCHES 4

/* The room `room[0 .. 2 * *rooms)` (stretches in the frame's coordinates, of the column from `left`
 * to `right`) less each outline wrap's blocked interval across the band [top, bottom) (one unit
 * when bottom <= top): an outline meets the band where it, grown by its top and bottom gap, does,
 * and blocks its x extent there (each edge's ends at the band's heights, rounded outward), grown
 * by its left and right gap, to the column's edge on the side it keeps text from; the pieces left
 * at least a quarter of the column wide, left to right, at most LITRYN_PUBLISHING_STRETCHES, in
 * place. Any number of outlines: past 64, their intervals take `allocator`'s storage for the
 * call. Deterministic. */
litryn_result litryn_publishing_outline_cut(
    const litryn_path_segment *rings, const litryn_publishing_wrap_outline *, size_t count,
    litryn_layout_unit left, litryn_layout_unit right, litryn_layout_unit top,
    litryn_layout_unit bottom, litryn_allocator allocator,
    litryn_layout_unit room[2 * LITRYN_PUBLISHING_STRETCHES], size_t *rooms);

/* The room a line has inside an outline's `rings` (page coordinates): the intervals of x that are
 * inside at every height of the band [top - inset[0], bottom + inset[2]) (a band of no height is
 * one unit), less the left inset, inset[3], and the right, inset[1], at its ends, within the column
 * [left, right), those at least a quarter of the column wide (4 * width >= right - left; so at most
 * LITRYN_PUBLISHING_STRETCHES), left to right, as pairs in out[0..2 * *count). Between the rings'
 * vertex heights each edge is straight: its x at both ends of each such part of the band, a left
 * edge rounded up and a right edge down, bounds what is inside throughout. Integer arithmetic only.
 * Temporary storage from `allocator`. */
litryn_result litryn_publishing_room(const litryn_path_segment *rings, size_t count,
                                     const litryn_layout_unit inset[4], litryn_layout_unit left,
                                     litryn_layout_unit right, litryn_layout_unit top,
                                     litryn_layout_unit bottom, litryn_allocator allocator,
                                     litryn_layout_unit out[2 * LITRYN_PUBLISHING_STRETCHES],
                                     size_t *out_count);

/* A drawn shape's box, or a line's start and end, each rounded once from its exact sum, and its
 * stroke's width (zero when it strokes nothing). Line direction is retained; positive extents or a
 * stroke width that collapse at native precision refuse. A rectangle's corner radii (LANGUAGE
 * §5, its `corner`, litryn_publishing_corner_part's), top-left, top-right, bottom-right,
 * bottom-left, are each rounded once and limited to half the box's shorter side; all zero when it
 * has none. */
typedef struct litryn_publishing_graphic_box
{
    litryn_layout_unit left, top, right, bottom, stroke;
    litryn_layout_unit corner[4];
} litryn_publishing_graphic_box;

litryn_result litryn_publishing_graphic_materialize(const litryn_publishing_graphic *,
                                                    const litryn_publishing_corner *corner,
                                                    litryn_publishing_graphic_box *);

/* A box's stroke written by edge (LANGUAGE §5, §12), for the box of `g`'s exact lengths:
 * `painted` has bit k for each edge k (top, right, bottom, left) that paints, `stroke` its width
 * and `at` where its line runs, the box's edge moved by half the width into the box (`align:
 * inside`) or out of it (`outside`), or not (centred): y for the top and bottom, x for the right
 * and left, each rounded once from its exact sum. An edge that paints nothing has zeros. A width
 * that collapses at native precision refuses; outputs unchanged on error. */
typedef struct litryn_publishing_edge_box
{
    unsigned painted;
    litryn_layout_unit stroke[4], at[4];
} litryn_publishing_edge_box;

litryn_result litryn_publishing_edges_materialize(const litryn_publishing_graphic *,
                                                  const litryn_publishing_stroke_edges *,
                                                  litryn_publishing_edge_box *);

/* Native image placement. `frame` is the box an image is placed in, `image` the complete PNG and
 * `clip` what shows; `visible` is false when a clip misses the image entirely. Exact arithmetic
 * precedes one ties-even rounding at every boundary; out-of-range geometry refuses with unchanged
 * output. */
typedef struct litryn_publishing_image_box
{
    litryn_layout_unit frame[4], clip[4], image[4];
    bool visible;
} litryn_publishing_image_box;

/* A placed image: at x, y, its file's natural size or one length's scaling of it; frame, clip and
 * image are that one rectangle. Fitting and clipping are its groups'. */
litryn_result litryn_publishing_image_materialize(const litryn_publishing_image *,
                                                  const litryn_publishing_resource *file,
                                                  litryn_publishing_image_box *);
/* A figure's picture, `\group(width:, height:, fit:, content-align:, clip: bounds){\image(…)}`:
 * the box from the origin, the file's natural size fitted into it as a group fits its children
 * (none: natural size at its top left), placed by content-align (0 to 8, row by row from
 * top-left), and clipped to the box when `clip`. */
litryn_result litryn_publishing_picture_materialize(const litryn_quantity_length box[2],
                                                    const litryn_publishing_resource *file,
                                                    litryn_publishing_image_fit fit,
                                                    unsigned content_align, bool clip,
                                                    litryn_publishing_image_box *);
#endif
