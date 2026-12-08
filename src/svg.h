#ifndef LITRYN_SVG_H
#define LITRYN_SVG_H

#include "affine.h"
#include "litryn/allocator.h"
#include "litryn/result.h"
#include "path_geometry.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* SVG (1.1, and SVG 2's forms of the same) as an image's file: a closed subset read into native
 * paint, never rendered by a browser, run or fetched. A bounded XML reader (UTF-8, the five
 * predefined entities and character references, no DTD) and the elements `svg` (the root),
 * `g`, `defs`, `path` (every command; arcs as cubics), `rect`, `circle`, `ellipse`, `line`,
 * `polyline`, `polygon`, `linearGradient`, `radialGradient`, `stop` and `clipPath`, with `title`,
 * `desc` and `metadata` read for nothing and elements of other namespaces ignored. Paint: fill
 * and stroke (a colour, `none`, `currentColor` or a gradient by `url(#…)`), opacity, fill-opacity
 * and stroke-opacity, fill-rule, stroke width, caps, joins, miter limit and dashes; `transform`
 * lists, `viewBox` and `preserveAspectRatio`, `clip-path`; presentation attributes and the
 * `style` attribute. Coordinates and lengths are user units, px (1/96 in), pt, pc, in, cm or mm;
 * no percentage, em or ex. Arithmetic is IEEE double with + - * / and an iterated square root,
 * the same on every target, rounded once to Q31.32. */

typedef enum litryn_svg_refusal
{
    LITRYN_SVG_ADMITTED,
    LITRYN_SVG_MALFORMED,   /* Not XML or SVG this reads: syntax, a DTD, an encoding other than
                             * UTF-8, an attribute twice, a value that does not parse, a missing
                             * reference, a root that is no SVG `svg`. */
    LITRYN_SVG_SCRIPT,      /* A `script` element or an event attribute (on…). */
    LITRYN_SVG_REFERENCE,   /* A reference outside the file: an `href` or `url()` not `#…`. */
    LITRYN_SVG_EMBED,       /* `image` or `foreignObject`: content of another kind. */
    LITRYN_SVG_EFFECT,      /* A filter or a mask. */
    LITRYN_SVG_STYLE,       /* A style sheet: `style` element, `<?xml-stylesheet?>`, or CSS in
                             * a `style` attribute beyond declarations of presentation
                             * properties. */
    LITRYN_SVG_ANIMATION,   /* `animate`, `animateMotion`, `animateTransform`, `set`. */
    LITRYN_SVG_TEXT,        /* `text` and its parts: convert text to outlines. */
    LITRYN_SVG_UNSUPPORTED, /* Anything else outside the subset: `use`, `symbol`, `marker`,
                             * `pattern`, `switch`, `a`, a nested `svg`, visibility, paint
                             * order, vector effects, a dash offset, gradient spreads, focal
                             * points, stop opacity, more than eight stops, a gradient stroke,
                             * a percentage or font-relative length, an unknown attribute. */
    LITRYN_SVG_SIZE,        /* No natural size: neither an absolute width and height nor a
                             * `viewBox` giving one. */
    LITRYN_SVG_BOUND        /* Past the reader's bounds: memory, elements, depth, segments,
                             * coordinates. */
} litryn_svg_refusal;

/* What a drawing's item is: a scope around the items up to its CLOSE, or a shape's fill or
 * stroke. */
typedef enum litryn_svg_item_kind
{
    LITRYN_SVG_OPEN,
    LITRYN_SVG_CLOSE,
    LITRYN_SVG_FILL,
    LITRYN_SVG_STROKE
} litryn_svg_item_kind;

/* Most items a placed SVG's drawing holds: each shape's fill and stroke, and each scope. */
#define LITRYN_SVG_ITEMS 4096u

#define LITRYN_SVG_STOPS 8u
#define LITRYN_SVG_DASHES 8u

/* A gradient in its shape's user units: a linear one from (geometry[0], geometry[1]) to
 * (geometry[2], geometry[3]), a radial one centred at (geometry[0], geometry[1]) with radius
 * geometry[2]; padded beyond. Stops at exact fractions, never decreasing. */
typedef struct litryn_svg_gradient
{
    unsigned count; /* Two to eight; zero for none. */
    bool radial;
    int64_t geometry[4]; /* Q31.32 user units. */
    unsigned char rgb[LITRYN_SVG_STOPS][3];
    uint64_t at_numerator[LITRYN_SVG_STOPS], at_denominator[LITRYN_SVG_STOPS];
} litryn_svg_gradient;

typedef struct litryn_svg_item
{
    litryn_svg_item_kind kind;
    size_t offset; /* The element's first byte in the file. */
    /* OPEN: the scope's map from its children's units to its parent's, its opacity (Q31.32, one
     * opaque), and a clip in its children's units (clip_count segments from clip_first). */
    litryn_affine matrix;
    int64_t opacity;
    size_t clip_first, clip_count;
    bool clip_even_odd;
    /* FILL and STROKE: the outline, `count` segments from `first`, in user units, Q31.32. */
    size_t first, count;
    bool even_odd; /* FILL: the even-odd rule, else nonzero. */
    unsigned char rgb[3];
    litryn_svg_gradient gradient; /* FILL only; count zero for a colour. */
    /* STROKE: width, the miter limit (Q31.32; 4 is SVG's default), caps and joins as PDF numbers
     * them (butt, round, square; miter, round, bevel) and dashes (an even count). */
    int64_t width, miter;
    unsigned char cap, join;
    unsigned dash_count;
    int64_t dash[2 * LITRYN_SVG_DASHES];
} litryn_svg_item;

typedef struct litryn_svg_drawing
{
    /* The natural size, exactly, in inches: width_numerator / width_denominator by
     * height_numerator / height_denominator. */
    uint64_t width_numerator, width_denominator, height_numerator, height_denominator;
    /* The viewport's map from user units to the viewport scaled to the unit square (its
     * viewBox and preserveAspectRatio), a, b, c, d, e, f. Content outside the square is
     * clipped. */
    double viewport[6];
    /* Kept only when read with `keep`: the items in paint order and their segments. */
    const litryn_svg_item *items;
    size_t item_count;
    const litryn_path_segment *segments;
    size_t segment_count;
    size_t peak_bytes;
    size_t refused_at; /* A refusal's element or attribute, its byte offset; SIZE_MAX none. */
    /* Private: what litryn_svg_release returns. */
    litryn_svg_item *owned_items;
    litryn_path_segment *owned_segments;
    size_t item_capacity, segment_capacity;
} litryn_svg_drawing;

/* Whether bytes may be SVG: after an optional UTF-8 byte order mark and whitespace, `<`. No PNG,
 * JPEG or PDF begins so. */
bool litryn_svg_signature(const unsigned char *bytes, size_t count);

/* Reads the SVG in `bytes`: its natural size, and with `keep` its items, which stay in *out
 * until litryn_svg_release. All the read holds at once stays within `memory_bytes`, a drawing
 * at most `item_limit` items. Refused bytes return INVALID_ARGUMENT (LIMIT for BOUND) with *why,
 * and out->refused_at where known; allocation failure returns OUT_OF_MEMORY. */
litryn_result litryn_svg_read(litryn_allocator allocator, const unsigned char *bytes, size_t count,
                              size_t memory_bytes, size_t item_limit, bool keep,
                              litryn_svg_drawing *out, litryn_svg_refusal *why);
void litryn_svg_release(litryn_allocator allocator, litryn_svg_drawing *drawing);

/* The map from a drawing's user units onto `image`, left, top, right and bottom in Q31.32 page
 * units: the viewport's unit square onto that rectangle, in the reader's arithmetic. LIMIT when a
 * value leaves Q31.32. */
litryn_result litryn_svg_placement(const litryn_svg_drawing *drawing, const int64_t image[4],
                                   litryn_affine *out);

#endif
