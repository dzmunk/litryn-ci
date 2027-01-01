#ifndef LITRYN_PATH_GEOMETRY_H
#define LITRYN_PATH_GEOMETRY_H
#include "litryn/result.h"
#include "litryn/types.h"
#include "litryn/vector.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Vector geometry shared by shapes, clips and painted paths, in Q31.32 inches. A path is a list
 * of subpaths: MOVE, then LINE, QUAD and CUBIC, then CLOSE. No floating point anywhere, so every
 * host derives the same geometry. */
typedef enum litryn_path_verb
{
    LITRYN_PATH_MOVE,
    LITRYN_PATH_LINE,
    LITRYN_PATH_QUAD,
    LITRYN_PATH_CUBIC,
    LITRYN_PATH_CLOSE
} litryn_path_verb;

/* The end point is the last used of x and y: index 0 for MOVE and LINE, 1 for QUAD, 2 for CUBIC. */
typedef struct litryn_path_segment
{
    litryn_path_verb verb;
    int64_t x[3], y[3];
} litryn_path_segment;

/* Boolean results flatten and snap to this grid: 1/65536 inch, inside plus or minus 4096 inches. */
#define LITRYN_PATH_GRID_SHIFT 16u
#define LITRYN_PATH_GRID_RANGE (INT64_C(1) << 28)
/* Chord error of flattening curves, in grid units: 16/65536 is 1/4096 inch. */
#define LITRYN_PATH_FLATTEN_TOLERANCE 16

typedef struct litryn_path_limits
{
    size_t segments; /* Most segments in one input or result. */
    size_t work;     /* Remaining segment-pair inspections; a boolean spends this. */
} litryn_path_limits;

/* Append closed subpaths for the box left, top, right, bottom (right > left, bottom > top). */
litryn_result litryn_path_rectangle(int64_t left, int64_t top, int64_t right, int64_t bottom,
                                    litryn_vector *segments);
/* An ellipse in that box, as four cubics from one fixed kappa. */
litryn_result litryn_path_ellipse(int64_t left, int64_t top, int64_t right, int64_t bottom,
                                  litryn_vector *segments);
/* The same five and six segments, written into `out`. Both are exact under translation: moving
 * the box by whole units moves every point by the same units. */
litryn_result litryn_path_rectangle_segments(int64_t left, int64_t top, int64_t right,
                                             int64_t bottom, litryn_path_segment out[5]);
litryn_result litryn_path_ellipse_segments(int64_t left, int64_t top, int64_t right, int64_t bottom,
                                           litryn_path_segment out[6]);

/* Rounded corners (LANGUAGE §5), radii top-left, top-right, bottom-right, bottom-left: each
 * limited to half the box's shorter side, so arcs never overlap and stay circular; a negative one
 * is zero. */
void litryn_path_corners_clamp(int64_t width, int64_t height, int64_t radius[4]);
/* The box with those corners, radii already clamped: a move to the top edge's start, then clockwise
 * each edge of positive length and each corner of positive radius, a quarter circle as one cubic
 * whose handles are the radius times 4/3 tan(pi / 8), rounded once, and a close. At most ten
 * segments in `out`, `*count` of them; exact under translation. */
litryn_result litryn_path_rounded_rectangle_segments(int64_t left, int64_t top, int64_t right,
                                                     int64_t bottom, const int64_t radius[4],
                                                     litryn_path_segment out[10], size_t *count);
/* The same box's outline open at its top edge (`top_open`) or its bottom edge, whose corners must
 * be square: a box broken there (a paragraph box across columns, LANGUAGE §6). It runs
 * clockwise from the open edge's end round to its start, each corner as above, and stays open; its
 * implied closing edge is the open one. At most eight segments. */
litryn_result litryn_path_rounded_open_segments(int64_t left, int64_t top, int64_t right,
                                                int64_t bottom, const int64_t radius[4],
                                                bool top_open, litryn_path_segment out[8],
                                                size_t *count);

/* One rounded corner's quarter circle about the centre x, y, `radius` positive, drawn clockwise
 * as a rounded rectangle draws it (above): `corner` 0 top-left from its left side's top, 1
 * top-right from the top's right end, 2 bottom-right, 3 bottom-left: `out` holds the one cubic.
 * With `halves`, it is split at its middle instead (de Casteljau at one half, each new point the
 * floor of its exact value, the middle shared), two cubics in `out`: the first to the middle, the
 * second on from it. Exact under translation. A centre or radius beyond +-2^58 is a limit. */
litryn_result litryn_path_corner_arc(int64_t x, int64_t y, int64_t radius, unsigned corner,
                                     bool halves, litryn_path_segment *out);

/* The arc of an ellipse whose half axes are `radius`, not turned, from `from` to `to` (LANGUAGE
 * §5): with the clock or against it, and by the longer of the two ways round or the shorter. Its
 * ends say where the centre is. It is one, two, four or eight equal pieces, each at most 45
 * degrees and one cubic, less than 1/200,000 of the radius off it, in `out`; the last ends at `to`
 * exactly. *count is 0 where the radius is too small to reach from one end to the other, and one
 * straight piece where the ends are one point. A coordinate or a radius beyond +-2^45 is a limit, a
 * radius of nothing invalid. */
litryn_result litryn_path_arc(const int64_t from[2], const int64_t to[2], const int64_t radius[2],
                              bool clockwise, bool longer, litryn_path_segment out[8],
                              size_t *count);

/* The open path through `count` places, two at least, each level with the one before or upright
 * from it, from the first of them: a turn is a quarter circle of `radius`, or of as much of it as
 * the pieces beside it have room for, half of one that turns at both ends. *made segments, at most
 * 2 * count - 2, in `out`. */
litryn_result litryn_path_right_angles(const int64_t (*at)[2], size_t count, int64_t radius,
                                       litryn_path_segment *out, size_t *made);

/* What of that path lies outside `box` (left, top, right, bottom), each part of it a path of its
 * own with its turns, whose pieces may slant where it doesn't turn: *made segments, at most
 * 4 * count, in `out`, none where all of it lies inside. */
litryn_result litryn_path_beside_box(const int64_t (*at)[2], size_t count, int64_t radius,
                                     const int64_t box[4], litryn_path_segment *out, size_t *made);

/* An arrowhead (LANGUAGE §5) for a stroke `width` wide whose end is at x, y, going on along
 * dx, dy, filled in the stroke's paint: 1 `arrow`, a barbed head with its notch at the end, its
 * tip three widths beyond and its back corners one width behind, two widths to each side; 2
 * `triangle`, its base across the end, four widths wide, and its tip four widths beyond; 3
 * `circle`, four widths across, centred on the end; 4 `bar`, one width thick and four long,
 * centred across the end. A head covers the stroke's own end, whatever its cap. The direction is
 * scaled into [2^29, 2^30), its length an integer square root, and each offset rounded toward
 * zero once, so every host derives the same head. Writes `*count` absolute segments, a closed
 * outline. A zero direction or a kind out of range is invalid; past +-2^62 is a limit. */
litryn_result litryn_path_head(unsigned kind, int64_t x, int64_t y, int64_t dx, int64_t dy,
                               int64_t width, litryn_path_segment out[6], size_t *count);

/* How far past the stroke's end the tip of that head is, for a stroke `width` wide; zero for no
 * head (kind 0). */
int64_t litryn_path_head_reach(unsigned kind, int64_t width);

/* The box holding the path: every end point, and each curve's extremes on each axis, not its
 * handles: a quadratic's exactly, rounded outward to the unit; a cubic's by integer halving, never
 * inside the curve and at most three units outside it; a curve with no current point, or beyond
 * +-2^61, by its points. false for a path with no points. */
bool litryn_path_bounds(const litryn_path_segment *, size_t count, int64_t out[4]);

/* One straight edge from (x[0], y[0]) to (x[1], y[1]), in grid units. */
typedef struct litryn_path_edge
{
    int64_t x[2], y[2];
} litryn_path_edge;

/* Append the path's outlines as the edges a fill sees, in grid units, flattened exactly as a
 * boolean flattens its operands: each outline closed, curves by uniform steps within
 * LITRYN_PATH_FLATTEN_TOLERANCE, every point rounded to the grid once, edges of no length left
 * out. More than `limit` edges in `edges` or a point outside the grid range is
 * LITRYN_ERROR_LIMIT, leaving `edges` (of litryn_path_edge) at its earlier length. */
litryn_result litryn_path_flatten(const litryn_path_segment *, size_t count, size_t limit,
                                  litryn_vector *edges);

/* Append one path's edges in its own order, flattened as litryn_path_flatten flattens them, but
 * open: no edge closes it except a written close, after which nothing may follow (*closed true).
 * It starts at its origin, or at a first move, and holds one subpath; a move after an edge is
 * another, LITRYN_ERROR_INVALID_ARGUMENT. Text
 * on a path follows these edges (LANGUAGE §5). Failure leaves `edges` at its earlier length. */
litryn_result litryn_path_flatten_open(const litryn_path_segment *, size_t count, size_t limit,
                                       litryn_vector *edges, bool *closed);

/* The length of a chord of grid deltas dx and dy (each within twice the grid range) in Q31.32
 * inches: floor(sqrt((dx^2 + dy^2) * 2^32)) exactly, so under 2^-32 inch short of the real one. */
litryn_result litryn_path_chord_length(int64_t dx, int64_t dy, int64_t *out);

/* A straight piece of a path text follows (LANGUAGE §5): its ends in
 * Q31.32 inches, its length (litryn_path_chord_length) and the distance along the path to its
 * start, the sum of the lengths before it. */
typedef struct litryn_path_chord
{
    int64_t x0, y0, x1, y1, start, length;
} litryn_path_chord;

/* Append the chords of one open path (litryn_path_flatten_open), translated by (x, y) Q31.32,
 * to `chords` (of litryn_path_chord); *length is their total and *closed whether a close ends
 * it. Failure leaves `chords` at its earlier length. */
litryn_result litryn_path_chords(const litryn_path_segment *, size_t count, size_t limit, int64_t x,
                                 int64_t y, litryn_vector *chords, int64_t *length, bool *closed);

/* The place `at` along the chords: the point of the chord holding it, the later chord at a
 * vertex (before their start the first chord, past their end the last, followed on), its offset
 * from that chord's start by exact ratio truncated toward zero, and that chord's unit direction in
 * Q31.32 (each part truncated toward zero), reversed when `reversed`. Integer arithmetic only. */
litryn_result litryn_path_place(const litryn_path_chord *, size_t count, int64_t at, bool reversed,
                                int64_t place[2], int64_t turn[2]);

/* The length of (dx, dy), each within 2^61: floor(sqrt(dx^2 + dy^2)). */
litryn_result litryn_path_length(int64_t dx, int64_t dy, int64_t *out);

/* How far along the way from `from` to `to`, `*at` of its `*whole`, it first comes within `margin`
 * of an outline's edges (of litryn_path_flatten), `*whole` where it never does. The points and the
 * margin are Q31.32 inches; the way is measured on the edges' grid, and what comes as near as a
 * unit of it more has met them. A point past the grid's range is a limit. */
litryn_result litryn_path_meets(const litryn_path_edge *edges, size_t count, const int64_t from[2],
                                const int64_t to[2], int64_t margin, int64_t *at, int64_t *whole);

/* The place `at` of `whole` of the way from `from` to `to`, each axis truncated toward `from`: an
 * axis on which both are alike stays there. `at` and `whole` are not negative, `whole` not zero. */
litryn_result litryn_path_between(const int64_t from[2], const int64_t to[2], int64_t at,
                                  int64_t whole, int64_t out[2]);

/* The unit vector of (dx, dy), each within 2^61: each part times 2^32 over floor(sqrt(dx^2 +
 * dy^2)), exact ratios truncated toward zero, as a chord's direction is (litryn_path_place);
 * INVALID_ARGUMENT for the zero vector. Text on a path's gravity. */
litryn_result litryn_path_unit(int64_t dx, int64_t dy, int64_t out[2]);

typedef enum litryn_path_combine_kind
{
    LITRYN_PATH_UNION,
    LITRYN_PATH_INTERSECT,
    LITRYN_PATH_SUBTRACT /* The first operand minus all the others. */
} litryn_path_combine_kind;

/* One operand, filled non-zero. */
typedef struct litryn_path_operand
{
    const litryn_path_segment *segments;
    size_t count;
} litryn_path_operand;

#define LITRYN_PATH_MAX_OPERANDS 16u

/* Append the boolean of the operands as closed polygon rings to `out`, nonzero-fill, in a stable
 * order. Curves flatten; all coordinates snap to the grid; every intersection and winding test is
 * integer arithmetic. An empty result appends nothing. A coordinate outside the grid range, too
 * many segments, exhausted work, or a numerically unresolvable arrangement is LITRYN_ERROR_LIMIT,
 * leaving `out` at its earlier length. Temporary storage uses out's allocator. */
litryn_result litryn_path_combine(litryn_path_combine_kind, const litryn_path_operand *,
                                  size_t count, litryn_path_limits *, litryn_vector *out);
#endif
