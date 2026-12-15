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
 * `desc` and `metadata` read for nothing and elements of other namespaces ignored, and `text` with
 * `tspan`, `tref` and `textPath` as runs its document sets (TEXT items). Paint: fill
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
    LITRYN_SVG_TEXT,        /* Text the reader does not read into runs: a `tspan`, `tref` or
                             * `textPath` outside `text` or inside another; a font-size
                             * keyword, bolder or lighter; the `font`
                             * shorthand, and baselines, writing modes, direction, bidi,
                             * font-variant, font-stretch or kerning at other than their initial
                             * values; text-decoration on an element that is no text content
                             * element. */
    LITRYN_SVG_UNSUPPORTED, /* Anything else outside the subset: `marker`, `pattern`,
                             * `switch`, `a`, visibility, paint order, vector effects, a zero
                             * dash or a dash offset, gradient spreads, focal points, stop
                             * opacity, more than eight stops, a gradient stroke, a clip of
                             * several shapes or in box units, a font-relative length or an
                             * unresolvable percentage, an unknown attribute. */
    LITRYN_SVG_SIZE,        /* No natural size: neither an absolute width and height nor a
                             * `viewBox` giving one. */
    LITRYN_SVG_BOUND        /* Past the reader's bounds: memory, elements, depth, segments,
                             * coordinates. */
} litryn_svg_refusal;

/* What a drawing's item is: a scope around the items up to its CLOSE, a shape's fill or stroke,
 * or a run of text. */
typedef enum litryn_svg_item_kind
{
    LITRYN_SVG_OPEN,
    LITRYN_SVG_CLOSE,
    LITRYN_SVG_FILL,
    LITRYN_SVG_STROKE,
    LITRYN_SVG_TEXT_RUN,
    LITRYN_SVG_TEXT_DECORATION
} litryn_svg_item_kind;

/* A TEXT_DECORATION's lines (litryn_svg_item.decoration). */
#define LITRYN_SVG_UNDERLINE 1u
#define LITRYN_SVG_OVERLINE 2u
#define LITRYN_SVG_LINE_THROUGH 4u

/* A TEXT_DECORATION's line style (litryn_svg_item.decoration_style, text-decoration-style). */
typedef enum litryn_svg_line_style
{
    LITRYN_SVG_SOLID,
    LITRYN_SVG_DOUBLE,
    LITRYN_SVG_DOTTED,
    LITRYN_SVG_DASHED,
    LITRYN_SVG_WAVY
} litryn_svg_line_style;

/* A TEXT_DECORATION's text-decoration-skip-ink (litryn_svg_item.skip_ink, CSS Text Decoration 4
 * §2.6): its underline and overline interrupted where they cross glyph ink, but not over Han,
 * Hiragana, Katakana, Bopomofo or Hangul text (auto); continuous (none); interrupted everywhere
 * (all). */
typedef enum litryn_svg_skip_ink
{
    LITRYN_SVG_SKIP_AUTO,
    LITRYN_SVG_SKIP_NONE,
    LITRYN_SVG_SKIP_ALL
} litryn_svg_skip_ink;

/* Most items a placed SVG's drawing holds: each shape's fill and stroke, and each scope. */
#define LITRYN_SVG_ITEMS 4096u

/* A gradient's stop: its colour at an exact fraction of the way along. */
typedef struct litryn_svg_stop
{
    unsigned char rgb[3];
    uint64_t at_numerator, at_denominator;
} litryn_svg_stop;

/* A gradient in its shape's user units: a linear one from (geometry[0], geometry[1]) to
 * (geometry[2], geometry[3]); a radial one the unit circle's image under the map
 * (geometry[2], geometry[3], geometry[4], geometry[5], geometry[0], geometry[1]), (x, y) to
 * (g2 x + g4 y + g0, g3 x + g5 y + g1): an ellipse about (g0, g1), and a circle of radius r
 * written (r, 0, 0, r); padded beyond. Its stops are `count` of the drawing's `stops` from
 * `first`, never decreasing. */
typedef struct litryn_svg_gradient
{
    size_t first, count; /* Two or more; zero for none. */
    bool radial;
    int64_t geometry[6]; /* Q31.32 user units; a linear one's last two zero. */
} litryn_svg_gradient;

/* A gradient fill as read before it is placed onto its object (SVG 1.1 §13.2): its stops
 * (`stops`: count, rgb and offsets as litryn_svg_gradient's; its geometry unused), whether its
 * units are the user space's (gradientUnits="userSpaceOnUse") or its object's bounding box, its
 * gradientTransform (a, b, c, d, e, f) and its geometry in those units: x1, y1, x2, y2 of a linear
 * one, cx, cy and r of a radial one (its focus at its centre). A text's box gradient waits for its
 * glyph cells (litryn_svg_drawing.gradients); a shape's is placed as it is read. */
typedef struct litryn_svg_box_gradient
{
    litryn_svg_gradient stops;
    bool user;
    double transform[6], geometry[4];
} litryn_svg_box_gradient;

/* Places `g`, its stops read from `stops`, onto `box` (left, top, right, bottom in the object's
 * user units; unread for user units): *out with explicit geometry in user units, or `out->count`
 * zero and `rgb` its one colour (a single stop, or a linear one of no length: its last stop's), or
 * *none (no stops, or a box of no area under box units, a map with no area). A radial one under a
 * map that keeps no circle is the ellipse that map makes of it (the gradient's geometry is in the
 * space its gradientTransform and box units map); one of radius zero is its last stop's colour
 * (SVG 1.1 §13.2.3). False with *why (BOUND: geometry past Q31.32). */
bool litryn_svg_gradient_place(const litryn_svg_box_gradient *g, const litryn_svg_stop *stops,
                               const double box[4], litryn_svg_gradient *out, unsigned char rgb[3],
                               bool *none, litryn_svg_refusal *why);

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
     * them (butt, round, square; miter, round, bevel) and dashes: an even count of the drawing's
     * `dashes` from dash_first. */
    int64_t width, miter;
    unsigned char cap, join;
    size_t dash_first, dash_count;
    /* TEXT_RUN: a `text`'s or a `tspan`'s characters, which its document sets in one line, filled
     * with rgb: text_length bytes of UTF-8 from text_first of the drawing's `text`, white space
     * collapsed as SVG's default xml:space has it (tab, line feed and carriage return are spaces;
     * no space at either end or after another); its `font-family` list as written, family_length
     * bytes from family_first (zero for none); its anchor point (x, y) and font-size, Q31.32 user
     * units; its font-weight (1 to 1000), font-style (italic or oblique) and text-anchor (0
     * start, 1 middle, 2 end). */
    size_t text_first, text_length, family_first, family_length;
    int64_t x, y, size;
    unsigned weight;
    bool italic;
    unsigned char anchor;
    /* TEXT_RUN of a positioned `text` (one whose characters take their own places, SVG 2
     * §11.5.1, or whose runs go on from where the one before ends): every run of it has
     * place_count, one place a character (Unicode scalar) of its text from place_first of the
     * drawing's `places`, and x and y are unused; laid out together at paint, from its first run
     * (`start`) on. A run that paints nothing (`unpainted`: no fill, hidden or transparent) still
     * advances the runs after it. Zero for a text whose every run stands at its own x and y. */
    size_t place_first, place_count;
    bool start, unpainted;
    /* TEXT_RUN of a positioned text inside a `textPath`: its path, one past its index in the
     * drawing's `paths`; zero for none. Its places are along the path (x) and across it (y). */
    size_t path;
    /* TEXT_RUN of a positioned text: the `textLength`s it is set in (SVG 2 §11.5.2), each one past
     * its index in the drawing's `fits`, zero for none: its `text`'s, its `textPath`'s and its own
     * element's (a `tspan`'s or `tref`'s), outermost first. */
    size_t fit[3];
    /* TEXT_RUN with a stroke (`stroked`): its glyphs' outlines stroked after they are filled
     * (unless `unfilled`), as a shape's are, in stroke_rgb with width, miter, cap, join and dashes
     * above; each paint then at its own opacity, fill_opacity and stroke_opacity (Q31.32), not in
     * a scope of the run's. */
    bool stroked, unfilled;
    unsigned char stroke_rgb[3];
    int64_t fill_opacity, stroke_opacity;
    /* TEXT_RUN of a positioned text: letter-spacing after each of its clusters and word-spacing
     * after each space, Q31.32 user units (CSS Text 3 §8). */
    int64_t letter_spacing, word_spacing;
    /* TEXT_RUN filled with a gradient: in user units, `gradient` as a FILL's; in its object's
     * box units, the one its whole `text` element's glyph cells place at paint (SVG 2 §8.10's
     * bounding box of a text), one past its index in the drawing's `gradients`; zero for none. */
    size_t box_gradient;
    /* TEXT_DECORATION (CSS Text Decoration 3, SVG 2 §11.12): the lines of a positioned text's
     * element that decorates, or of an element around the text whose decoration reaches it
     * (LITRYN_SVG_UNDERLINE and so on) across the glyphs of the runs from
     * item decorated[0] to before decorated[1], in that element's paint as a run's (rgb, gradient,
     * box_gradient, stroke, unfilled) and with its family, weight, italic and size, whose face's
     * lines it draws; its underline and overline before those runs, its line-through after
     * them. Its text-decoration-style (litryn_svg_line_style), and its text-decoration-thickness
     * (Q31.32 user units, a percentage resolved against its font size) where one was given
     * (`thick`), else the face's; its element's text-decoration-skip-ink (litryn_svg_skip_ink),
     * inherited, which governs every line it draws whatever the text under it says. */
    unsigned char decoration;
    size_t decorated[2];
    unsigned char decoration_style;
    bool thick;
    int64_t thickness;
    unsigned char skip_ink;
} litryn_svg_item;

/* A text content element's `textLength` (Q31.32 user units, not negative) and whether its
 * `lengthAdjust` is spacingAndGlyphs (its glyphs stretched with their advances) or spacing. */
typedef struct litryn_svg_fit
{
    int64_t length;
    bool glyphs;
} litryn_svg_fit;

/* A `textPath`'s path (SVG 2 §11.8): `count` segments from `first` of the drawing's segments, in
 * its text's user units (the referenced element's own transform applied), its start offset
 * (`offset`: Q31.32 user units, or with `percent` a Q31.32 fraction of the path's length, one the
 * whole), whether its text stands on its right side (side="right": the path reversed) and whether
 * its glyphs are bent along it (method="stretch") rather than turned upright onto it ("align"). */
typedef struct litryn_svg_text_path
{
    size_t first, count;
    int64_t offset;
    bool percent, right, stretch;
} litryn_svg_text_path;

/* A character's own place in a positioned text's run (litryn_svg_item.place_count): `set` bits
 * 1 x, 2 y (absolute; each starts a text chunk), 4 dx, 8 dy (shifts of the current text position
 * before it), 16 rotate (its glyphs turned about their origin by (cos, sin), Q31.32); lengths in
 * user units, Q31.32. Each value is the one SVG's lists give the character: the run element's
 * own, else its `text`'s, indexed by addressable character in UTF-16 code units (an astral
 * character takes two entries and only its first counts); rotate's last value repeats. */
typedef struct litryn_svg_place
{
    unsigned char set;
    int64_t x, y, dx, dy, turn[2];
} litryn_svg_place;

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
    const char *text; /* The runs' characters and families. */
    size_t text_bytes;
    const litryn_svg_place *places; /* Positioned runs' characters' places. */
    size_t place_count;
    const litryn_svg_text_path *paths; /* Its `textPath`s' paths. */
    size_t path_count;
    const litryn_svg_fit *fits; /* Its text content elements' textLengths. */
    size_t fit_count;
    const litryn_svg_box_gradient *gradients; /* Its texts' box gradients. */
    size_t gradient_count;
    const litryn_svg_stop *stops; /* Its gradients' stops. */
    size_t stop_count;
    const int64_t *dashes; /* Its strokes' dash lengths, Q31.32 user units. */
    size_t dash_count;
    /* The TEXT_RUN items read, kept or not, and the first one's element (SIZE_MAX for none). */
    size_t text_runs, text_at;
    size_t peak_bytes;
    size_t refused_at; /* A refusal's element or attribute, its byte offset; SIZE_MAX none. */
    /* Private: what litryn_svg_release returns. */
    litryn_svg_item *owned_items;
    litryn_path_segment *owned_segments;
    char *owned_text;
    litryn_svg_place *owned_places;
    litryn_svg_text_path *owned_paths;
    litryn_svg_fit *owned_fits;
    litryn_svg_box_gradient *owned_gradients;
    litryn_svg_stop *owned_stops;
    int64_t *owned_dashes;
    size_t item_capacity, segment_capacity, text_capacity, place_capacity, path_capacity,
        fit_capacity, gradient_capacity, stop_capacity, dash_capacity;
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
