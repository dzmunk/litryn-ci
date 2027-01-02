#ifndef LITRYN_MATH_LAYOUT_H
#define LITRYN_MATH_LAYOUT_H
#include "math_parse.h"
#include <stdint.h>

/* Maths layout (LANGUAGE §12 "Maths"): an atom tree set by TeX's rules (The TeXbook,
 * Appendix G) with the OpenType MATH table's constants, as LuaTeX and XeTeX set OpenType maths.
 * Core and provider-free: a face is read only through litryn_math_face, which the HarfBuzz
 * provider implements (font_opentype.c). */

/* Every position and extent is an integer on one grid: LITRYN_MATH_GRID per design unit of the
 * face at the maths' own size. A script's metric m at p percent is m * p * 64 exactly; halving
 * (centring) and a mu (an eighteenth of an em) divide on it, rounding toward negative infinity,
 * and nothing else rounds. A consumer materializes each position once: grid * size /
 * (units_per_em * LITRYN_MATH_GRID). */
#define LITRYN_MATH_GRID INT64_C(6400)

/* The family of the release's maths face (LANGUAGE §7, dependencies/fonts/stix-two-math), which a
 * host adds to a document's faces when the document holds maths and which no document names. */
#define LITRYN_MATH_RELEASE_FAMILY "STIX Two Math"

/* The MathConstants record of the OpenType MATH table, in its order (ScriptPercentScaleDown is 0,
 * RadicalDegreeBottomRaisePercent 55): the same numbering as HarfBuzz's hb_ot_math_constant_t. */
enum
{
    LITRYN_MATH_SCRIPT_PERCENT = 0,
    LITRYN_MATH_SCRIPT_SCRIPT_PERCENT = 1,
    LITRYN_MATH_DELIMITED_SUB_FORMULA_MIN_HEIGHT = 2,
    LITRYN_MATH_DISPLAY_OPERATOR_MIN_HEIGHT = 3,
    LITRYN_MATH_AXIS_HEIGHT = 5,
    LITRYN_MATH_ACCENT_BASE_HEIGHT = 6,
    LITRYN_MATH_SUBSCRIPT_SHIFT_DOWN = 8,
    LITRYN_MATH_SUBSCRIPT_TOP_MAX = 9,
    LITRYN_MATH_SUBSCRIPT_BASELINE_DROP_MIN = 10,
    LITRYN_MATH_SUPERSCRIPT_SHIFT_UP = 11,
    LITRYN_MATH_SUPERSCRIPT_SHIFT_UP_CRAMPED = 12,
    LITRYN_MATH_SUPERSCRIPT_BOTTOM_MIN = 13,
    LITRYN_MATH_SUPERSCRIPT_BASELINE_DROP_MAX = 14,
    LITRYN_MATH_SUB_SUPERSCRIPT_GAP_MIN = 15,
    LITRYN_MATH_SUPERSCRIPT_BOTTOM_MAX_WITH_SUBSCRIPT = 16,
    LITRYN_MATH_SPACE_AFTER_SCRIPT = 17,
    LITRYN_MATH_UPPER_LIMIT_GAP_MIN = 18,
    LITRYN_MATH_UPPER_LIMIT_BASELINE_RISE_MIN = 19,
    LITRYN_MATH_LOWER_LIMIT_GAP_MIN = 20,
    LITRYN_MATH_LOWER_LIMIT_BASELINE_DROP_MIN = 21,
    LITRYN_MATH_STACK_TOP_SHIFT_UP = 22,
    LITRYN_MATH_STACK_TOP_DISPLAY_STYLE_SHIFT_UP = 23,
    LITRYN_MATH_STACK_BOTTOM_SHIFT_DOWN = 24,
    LITRYN_MATH_STACK_BOTTOM_DISPLAY_STYLE_SHIFT_DOWN = 25,
    LITRYN_MATH_STACK_GAP_MIN = 26,
    LITRYN_MATH_STACK_DISPLAY_STYLE_GAP_MIN = 27,
    LITRYN_MATH_FRACTION_NUMERATOR_SHIFT_UP = 32,
    LITRYN_MATH_FRACTION_NUMERATOR_DISPLAY_STYLE_SHIFT_UP = 33,
    LITRYN_MATH_FRACTION_DENOMINATOR_SHIFT_DOWN = 34,
    LITRYN_MATH_FRACTION_DENOMINATOR_DISPLAY_STYLE_SHIFT_DOWN = 35,
    LITRYN_MATH_FRACTION_NUMERATOR_GAP_MIN = 36,
    LITRYN_MATH_FRACTION_NUM_DISPLAY_STYLE_GAP_MIN = 37,
    LITRYN_MATH_FRACTION_RULE_THICKNESS = 38,
    LITRYN_MATH_FRACTION_DENOMINATOR_GAP_MIN = 39,
    LITRYN_MATH_FRACTION_DENOM_DISPLAY_STYLE_GAP_MIN = 40,
    LITRYN_MATH_RADICAL_VERTICAL_GAP = 49,
    LITRYN_MATH_RADICAL_DISPLAY_STYLE_VERTICAL_GAP = 50,
    LITRYN_MATH_RADICAL_RULE_THICKNESS = 51,
    LITRYN_MATH_RADICAL_EXTRA_ASCENDER = 52,
    LITRYN_MATH_RADICAL_KERN_BEFORE_DEGREE = 53,
    LITRYN_MATH_RADICAL_KERN_AFTER_DEGREE = 54,
    LITRYN_MATH_RADICAL_DEGREE_BOTTOM_RAISE_PERCENT = 55,
    LITRYN_MATH_CONSTANT_COUNT = 56
};

/* A glyph's facts in design units, +y up: its advance, ink box, italic correction and top accent
 * attachment (has_accent false when the MATH table gives none). */
typedef struct litryn_math_glyph_info
{
    int64_t advance, x_min, y_min, x_max, y_max, italic, accent;
    bool has_accent;
} litryn_math_glyph_info;

typedef struct litryn_math_variant
{
    litryn_u32 glyph;
    int64_t advance; /* Its height plus depth for a vertical variant. */
} litryn_math_variant;

/* One part of a glyph assembly, bottom to top (OpenType GlyphPartRecord). */
typedef struct litryn_math_part
{
    int64_t start_connector, end_connector, full_advance;
    litryn_u32 glyph;
    bool extender;
} litryn_math_part;

#define LITRYN_MATH_VARIANTS 32u
#define LITRYN_MATH_PARTS 16u

/* A maths face, bound to one face of the caller's fonts: immutable facts, read as often as the
 * layout needs. Each callback fills its outputs and returns LITRYN_OK, or an operational error. */
typedef struct litryn_math_face
{
    void *user;
    litryn_u32 units_per_em;
    int64_t constants[LITRYN_MATH_CONSTANT_COUNT];
    int64_t min_connector_overlap;
    /* The face's nominal glyph for a code point; *found false when it has none. */
    litryn_result (*glyph)(void *user, litryn_u32 codepoint, litryn_u32 *glyph, bool *found);
    litryn_result (*info)(void *user, litryn_u32 glyph, litryn_math_glyph_info *out);
    /* Its larger variants, smallest first (the glyph itself first), at most LITRYN_MATH_VARIANTS.
     */
    litryn_result (*variants)(void *user, litryn_u32 glyph, bool vertical,
                              litryn_math_variant out[LITRYN_MATH_VARIANTS], size_t *count);
    /* Its assembly's parts, at most LITRYN_MATH_PARTS; zero for none. */
    litryn_result (*assembly)(void *user, litryn_u32 glyph, bool vertical,
                              litryn_math_part out[LITRYN_MATH_PARTS], size_t *count);
    /* Its script-style alternate (`ssty`, level 1 for a script, 2 for a script's script), the
     * glyph itself when the face has none. */
    litryn_result (*script_glyph)(void *user, litryn_u32 glyph, unsigned level, litryn_u32 *out);
    /* Optional: its MATH kern (MathKernInfo) at a corner (LITRYN_MATH_KERN_*) and a height, both
     * in design units, +y up; zero where the table gives none. NULL: no glyph kerns. */
    litryn_result (*kern)(void *user, litryn_u32 glyph, unsigned corner, int64_t height,
                          int64_t *out);
} litryn_math_face;

/* A glyph's corners for litryn_math_face.kern, in OpenType's order. */
enum
{
    LITRYN_MATH_KERN_TOP_RIGHT,
    LITRYN_MATH_KERN_TOP_LEFT,
    LITRYN_MATH_KERN_BOTTOM_RIGHT,
    LITRYN_MATH_KERN_BOTTOM_LEFT
};

/* A glyph set at `level` (0 the maths' size, 1 a script's, 2 a script's script: percent[level]
 * of it), its origin at (x, y) from the box's origin on its baseline, +y up, on the grid. */
typedef struct litryn_math_glyph
{
    litryn_u32 glyph;
    unsigned char level;
    int64_t x, y;
} litryn_math_glyph;

/* A filled rule (a fraction's bar, a radical's overbar): its bottom left at (x, y), +y up. */
typedef struct litryn_math_rule
{
    int64_t x, y, width, height;
} litryn_math_rule;

/* A piece of inline maths between two of its breaks (math_parse.h), on the grid from the box's
 * origin: from `start`, where its first atom stands, to `end`, where its last atom's box ends; the
 * space between one piece's end and the next one's start is discarded where it breaks. Its glyphs
 * and rules are those of the layout's before glyph_end and rule_end and after the piece before's;
 * its height and depth its atoms'. `penalty` is its break's, zero for the last piece. The pieces
 * cut the box in order: 0 <= start <= end <= the next's start, and the last ends at its width. */
typedef struct litryn_math_piece
{
    int64_t start, end, height, depth;
    size_t glyph_end, rule_end;
    litryn_u32 penalty;
} litryn_math_piece;

/* A space of inline maths' outermost list that stretches or shrinks in a justified line, as TeX's
 * glue there does (plain.tex: \medmuskip=4mu plus 2mu minus 4mu, \thickmuskip=5mu plus 5mu, set
 * between atoms in display and text styles only; `\:`, `\>` and `\;` written out): its stretch
 * and shrink on the grid, and the layout's glyphs and rules before it (those it moves when it
 * changes, never those before). It stands in piece `piece`, or, `gap`, in the space after that
 * piece. A nested list (a script, fraction, radical, fence, group or matrix) is set at its natural
 * width, as TeX's hpack(natural) sets it, so its spaces never change. Thin spaces, `\!`, `\quad`,
 * `\qquad`, `\ ` and `~` stay rigid. At most LITRYN_MATH_GLUE_RUN of a piece's spaces, and of a
 * gap's, are recorded; any after them stay rigid. Display maths records none. */
typedef struct litryn_math_glue
{
    int64_t stretch, shrink;
    size_t glyph, rule, piece;
    bool gap;
} litryn_math_glue;

#define LITRYN_MATH_GLUE_RUN 255u

typedef struct litryn_math_layout
{
    litryn_allocator allocator;
    litryn_math_glyph *glyphs;
    size_t glyph_count;
    litryn_math_rule *rules;
    size_t rule_count;
    litryn_math_glue *glues; /* In order along the box. */
    size_t glue_count;
    int64_t width, height,
        depth;                /* The box, on the grid: height above the baseline, depth below. */
    unsigned char percent[3]; /* Each level's size, percent: 100, then the face's two. */
    /* One piece per break and one more; display maths is one piece, the whole box. */
    litryn_math_piece *pieces;
    size_t piece_count;
} litryn_math_layout;

typedef enum litryn_math_layout_problem
{
    LITRYN_MATH_LAID_OUT = 0,
    /* The face has no glyph for a character the maths sets (3153, at its payload bytes), which is
     * its glyph 0, the face's box. */
    LITRYN_MATH_LAYOUT_GLYPH,
    /* A piece past the grid's range (LITRYN_MATH_EXTENT, at the maths), cut there. */
    LITRYN_MATH_LAYOUT_EXTENT
} litryn_math_layout_problem;

/* What a piece sets stays within this many grid units of the piece's start and of the baseline,
 * so that a glyph's place fits the 32-bit offsets of a shaping record: 2^31 / LITRYN_MATH_GRID
 * design units, 335 em at 1000 units per em. A formula of any number of pieces has no bound. */
#define LITRYN_MATH_EXTENT (INT64_C(2147483647))

typedef struct litryn_math_layout_report
{
    litryn_math_layout_problem problem;
    size_t start, length; /* Payload bytes. */
} litryn_math_layout_report;

/* Lays `tree` (parsed from `payload`) out in display style (an `\equation`) or text style
 * (inline). The first thing it could not set as written is in *report, with what stands in for it
 * in *out. *out is zeroed first; destroy it after a layout. */
litryn_result litryn_math_layout_build(litryn_allocator, const litryn_math_tree *,
                                       const unsigned char *payload, const litryn_math_face *,
                                       bool display, litryn_math_layout *out,
                                       litryn_math_layout_report *report);
void litryn_math_layout_destroy(litryn_math_layout *);

#endif
