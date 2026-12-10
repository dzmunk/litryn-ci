#ifndef LITRYN_EFFECT_RASTER_H
#define LITRYN_EFFECT_RASTER_H
#include "affine.h"
#include "litryn/allocator.h"
#include "litryn/result.h"
#include "path_geometry.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A group's shadow and glow (LANGUAGE §5) as pixels, the one thing paint rasterizes: the
 * group's coverage sampled 4 by 4 per pixel, blurred by three box passes per axis approximating a
 * Gaussian of standard deviation blur / 2, then given the effect's paint and opacity. Integer
 * arithmetic only, on the caller's allocator, so every host computes the same bytes. */

/* An effect's pixels on a side: the raster's arithmetic (a row's 4 samples a pixel and its sums in
 * 32 bits), 218 inches at the finest step, past PDF's largest page (200 inches). How many pixels an
 * effect and a page's effects have is bounded by nothing but the memory the caller's allocator
 * gives: a byte a pixel while one is computed (its alpha), and what its PNG keeps after. */
#define LITRYN_EFFECT_SIDE 65536u
/* A pixel's side is blur / 4 on a 1/1200 inch grid, from 1/300 inch to 1/36 inch (33/1200). */
#define LITRYN_EFFECT_STEP_MIN 4u
#define LITRYN_EFFECT_STEP_MAX 33u
/* The most cuts one stroke's dashes make: a dash too short to follow is bounded work. How many
 * edges an effect's outlines flatten to is bounded by memory alone. */
#define LITRYN_EFFECT_CUTS ((size_t)1 << 20)

typedef enum litryn_effect_op
{
    LITRYN_EFFECT_FILL, /* An opaque filled outline. */
    LITRYN_EFFECT_OPEN, /* A scope: what follows to its CLOSE, clipped and at an opacity. */
    LITRYN_EFFECT_CLOSE,
    LITRYN_EFFECT_STROKE, /* An opaque stroked outline (litryn_effect_stroke). */
    LITRYN_EFFECT_IMAGE,  /* An outline filled with an image's alpha (litryn_effect_item.pixels). */
    LITRYN_EFFECT_MASK    /* A mask's body: what follows to its CLOSE, whose coverage is the alpha
                           * of the OPEN right after that CLOSE, which must be `masked`. */
} litryn_effect_op;

/* A STROKE's line, in the item's own coordinates (before `matrix`): `width` and `miter` (the miter
 * limit, at least 1) Q31.32, `cap` 0 butt, 1 round, 2 square and `join` 0 mitred, 1 round, 2
 * bevelled, as PDF numbers them, and `dash_count` (even) positive lengths, on and off alternately
 * from each subpath's start, borrowed from the caller for the call. */

/* One step of the content, in paint order. Its outline is `path` moved by (dx, dy), then mapped
 * into raster space (the effect's own coordinates) by `matrix`; `even_odd` is its rule, else
 * non-zero. An OPEN with `clipped` clips to its outline (none: it clips everything); its
 * children composite source-over, then its alpha is times its mask's (a `masked` OPEN, which
 * follows its MASK's CLOSE at once: that body's children composited source-over, as an alpha soft
 * mask reads them), then times `opacity` (Q31.32 in [0, 1]), and composites over what is beneath
 * it. A MASK takes no outline, clip or opacity. */
typedef struct litryn_effect_item
{
    litryn_effect_op op;
    litryn_affine matrix;
    int64_t dx, dy;
    const litryn_path_segment *path;
    size_t count;
    bool even_odd, clipped, masked;
    int64_t opacity;
    /* A STROKE's line. A matrix that keeps the pen round (litryn_effect_round_pen: a rotation, a
     * uniform scale, a reflection) has the stroke taken in raster space at the width mapped along
     * x; any other strokes in pen space and maps the pieces (litryn_effect_coverage). */
    int64_t width, miter;
    unsigned char cap, join;
    size_t dash_count;
    const int64_t *dash;
    /* An IMAGE's samples: `pixels` straight RGBA, `pixel_width` by `pixel_height` (each 1 to
     * 65536), stretched over `place` (left, top, right, bottom in the item's own coordinates,
     * before `matrix`, which must be invertible); its outline, filled non-zero, is the window that
     * shows of it. A sample inside the window takes the alpha of the pixel holding its point
     * (below). */
    const unsigned char *pixels;
    uint32_t pixel_width, pixel_height;
    /* EXIF's orientation of those samples, 1 to 8 (0 is 1): `place` shows them turned so. */
    unsigned orientation;
    int64_t place[4];
    const unsigned char *digest; /* The pixels' file's SHA-256, for an owner's keys; not read. */
    /* A FILL of one glyph's outline as its face gives it (`path`, design units), for an owner's
     * keys: its font resources' namespace (litryn_font_resources_namespace, never reused for
     * other bytes), face value and glyph, which name that outline exactly; zero namespace for any
     * other outline. Not read. */
    litryn_u64 glyph_namespace, glyph_face;
    litryn_u32 glyph;
} litryn_effect_item;

/* Whether a map keeps a pen round, so a STROKE is taken in raster space: a = d and b = -c, or a =
 * -d and b = c, each within 2^-24 (products of rotations round apart that little; a pen that much
 * out of round is not seen). */
bool litryn_effect_round_pen(const litryn_affine *);

/* Text as the raster reads it: a glyph's outline in design units, taken once per glyph, filled
 * non-zero through the map that sets it on its line. The two functions below are the one
 * conversion from what a shaping provider gives to integers, so every host reads the same
 * outline: no floating-point arithmetic.
 *
 * A provider's outline coordinate, an IEEE 754 binary32 number of design units passed as its
 * bits, as Q31.32 design units: the nearest, ties away from zero (exact from 2^-9 up, so exact
 * for TrueType's integers and for CFF's 16.16 numbers as the provider gives them). A NaN, an
 * infinity or a magnitude of 2^20 or more is LITRYN_ERROR_LIMIT; *out is unchanged on failure. */
litryn_result litryn_effect_glyph_coordinate(uint32_t bits, int64_t *out);
/* The map from such an outline (y up) into its line's coordinates (y down): sx = size *
 * numerator / (denominator * upem) and sy = size / upem, each Q31.32 rounded half away from zero
 * (size Q31.32, numerator / denominator its horizontal scale), the outline's x times sx and y times
 * -sy, then, for a turned glyph, through `axes` (the images of its inline and block axes, Q31.32,
 * each entry's product rounded half away from zero; NULL upright), then moved to (x, y), its
 * origin: {sx a, sx b, -sy c, -sy d, x, y}, upright {sx, 0, 0, -sy, x, y}. */
litryn_result litryn_effect_glyph_map(int64_t size, uint32_t upem, litryn_u64 numerator,
                                      litryn_u64 denominator, const int64_t axes[4], int64_t x,
                                      int64_t y, litryn_affine *out);

/* Where an effect's pixels are: `width` by `height` pixels of `step` / 1200 inch, the first at
 * `origin` pixels from raster space's origin; `box` is each box pass's size (1 blurs nothing). */
typedef struct litryn_effect_grid
{
    int64_t origin[2];
    unsigned step, box;
    uint32_t width, height;
} litryn_effect_grid;

/* The grid for content inside `bounds` (left, top, right, bottom, Q31.32 in raster space) blurred
 * by `blur` (Q31.32, positive): the content's pixels and, on every side, room for the blur. A grid
 * of more than LITRYN_EFFECT_SIDE pixels on a side, or a blur past 256 inches, is
 * LITRYN_ERROR_LIMIT. *out is unchanged on failure. */
litryn_result litryn_effect_plan(const int64_t bounds[4], int64_t blur, litryn_effect_grid *out);

/* The grid's box in raster space, Q31.32, each edge rounded to the nearest unit. */
litryn_result litryn_effect_place(const litryn_effect_grid *, int64_t box[4]);

/* Coverage: each pixel's alpha, row by row, from the items' 16 samples, at (i + 1/2) / 4 of a
 * pixel. A stroke is the union of closed pieces, all turning the same way and filled non-zero, in
 * 1/65536 inch units after mapping, each subpath flattened as an open path
 * (litryn_path_flatten_open): a rectangle along each edge, half the width to each side (offsets
 * from the edge's normal at 2^30 scale, its length litryn_path_chord_length, rounded half away from
 * zero); at each vertex between two edges, and where a closed subpath closes, on the outer side a
 * bevel triangle, the miter quadrilateral when 1 / cos(turn / 2) is at most the limit (else the
 * bevel), or a disc for round; at an open end nothing (butt), a half-width square beyond it, or a
 * disc. A disc is the ellipse outline path_geometry draws, flattened as fills are. Dashes split
 * each subpath's flattened edges by length (each dash mapped as the width is), every dash an open
 * run with its caps; a closed subpath dashed is open at its start. A map that does not keep the pen
 * round (it skews, or scales unevenly) is taken apart as M = (M / s) (s I), s = floor(sqrt(a^2 +
 * b^2 + c^2 + d^2)): the pieces above are made in pen space (the path moved and scaled by s, the
 * width and dashes times s), each point then mapped by M / s (its translation rounded to grid
 * units), so a disc becomes the pen's ellipse and every piece is the item's own stroke mapped; M /
 * s lengthens nothing, so flattening's error stays within its bound. A subpath of no length covers
 * nothing. An image's sample is its point in Q31.32 inches (floored), mapped by the inverse of the
 * item's matrix (litryn_affine_invert), then the pixel whose cell holds it, column floor((x -
 * left) * pixel_width / (right - left)) and row likewise, none outside the image: its alpha a is
 * a / 255 of a sample (Q16, half up), composited source-over as a fill is. Each outline is
 * flattened as path_geometry flattens a boolean's operands; a sample is inside where its winding
 * (non-zero) or crossing count (even-odd) says, an edge crossing its row at or above it counting
 * and one ending exactly on it not. Per sample alpha is Q16; a pixel's is the 16 samples' mean in 0
 * to 255, rounded half up. Items must nest; geometry further than 2^23 samples from the grid is
 * LITRYN_ERROR_LIMIT. `alpha` holds width * height bytes and is unchanged on failure. */
litryn_result litryn_effect_coverage(litryn_allocator, const litryn_effect_item *, size_t count,
                                     const litryn_effect_grid *, unsigned char *alpha);
/* Oracle: the same pixels, each sample tested on its own against every edge. */
litryn_result litryn_effect_coverage_reference(litryn_allocator, const litryn_effect_item *,
                                               size_t count, const litryn_effect_grid *,
                                               unsigned char *alpha);

/* Three box passes along each row, then three along each column, each pass's mean rounded half
 * up, beyond the grid zero. An odd box is centred; an even one (SVG's feGaussianBlur) is centred
 * on the boundary before each pixel, then after it, then a box one wider centred. In place. */
litryn_result litryn_effect_blur(litryn_allocator, const litryn_effect_grid *,
                                 unsigned char *alpha);
/* Oracle: the same passes summed afresh at every pixel. */
litryn_result litryn_effect_blur_reference(litryn_allocator, const litryn_effect_grid *,
                                           unsigned char *alpha);

/* An effect image, its one kept form: a PNG of the pixels the effect paints, straight-alpha RGBA,
 * the paint `rgb` at every pixel with `alpha` times `opacity` (Q31.32 in [0, 1], rounded half up).
 * Indexed: palette entry i is the paint with tRNS alpha i, up to the largest alpha, and each
 * pixel's index its alpha; 8 bits, each row filtered (litryn_png_filter_row) and the rows
 * compressed by core's deflate, so the same pixels make the same bytes on every build. Allocated;
 * release it with litryn_effect_pixels_release. */
typedef struct litryn_effect_pixels
{
    unsigned char *png;
    size_t png_bytes;
} litryn_effect_pixels;

/* Test hook: the image, its zlib stream cut into IDAT chunks of at most `chunk` bytes, 1 to
 * LITRYN_EFFECT_IDAT (PNG's largest chunk, the one cut the effects make), so that every split is
 * proved to decode to the same pixels. Sizes no allocation can hold are
 * LITRYN_ERROR_OUT_OF_MEMORY. */
#define LITRYN_EFFECT_IDAT ((size_t)0x7fffffff)
litryn_result litryn_effect_image_chunked(litryn_allocator, const unsigned char *alpha,
                                          uint32_t width, uint32_t height, const unsigned rgb[3],
                                          int64_t opacity, size_t chunk, litryn_effect_pixels *out);
void litryn_effect_pixels_release(litryn_allocator, litryn_effect_pixels *);
/* The RGBA an effect image of this width and height paints, width * height * 4 bytes allocated at
 * *rgba (release them with litryn_deallocate, alignment 1), for a reader of pixels (PDF's samples
 * and soft mask, an enclosing effect's coverage): its stream inflated by core's inflater (pdf.h)
 * and its rows unfiltered. INVALID_ARGUMENT for bytes no effect image of that size has. */
litryn_result litryn_effect_pixels_decode(litryn_allocator, const litryn_effect_pixels *,
                                          uint32_t width, uint32_t height, unsigned char **rgba);
/* The paint of an effect image of this width and height, read from its chunks' headers, palette
 * and alphas alone (nothing inflated, nothing allocated): every palette entry that paint and entry
 * i's alpha i. So its zlib stream, read as 8-bit grey rows by PNG's predictors, is its pixels'
 * alpha, which PDF's soft mask takes as it is (an image of that paint over it paints the same
 * pixels). INVALID_ARGUMENT for bytes of any other shape. */
litryn_result litryn_effect_pixels_paint(const litryn_effect_pixels *, uint32_t width,
                                         uint32_t height, unsigned rgb[3]);

/* Coverage, blur and image in one: what paint draws for one effect. */
litryn_result litryn_effect_render(litryn_allocator, const litryn_effect_item *, size_t count,
                                   const litryn_effect_grid *, const unsigned rgb[3],
                                   int64_t opacity, litryn_effect_pixels *out);
/* A feather's soft mask (LANGUAGE §5): the coverage blurred as a blur of `feather` would blur it
 * (standard deviation feather / 2 on the grid planned for it), then each alpha a made max(0,
 * 2a - 255), so the mask is opaque well inside and fades to nothing at the content's edge; white,
 * at that alpha. */
litryn_result litryn_effect_render_feather(litryn_allocator, const litryn_effect_item *,
                                           size_t count, const litryn_effect_grid *,
                                           litryn_effect_pixels *out);
#endif
