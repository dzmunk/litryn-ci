#ifndef LITRYN_RUN_RECORD_H
#define LITRYN_RUN_RECORD_H
#include "font_resources.h"
#include "ink.h"
#include "layout_unit.h"
#include "line_compose.h"
#include "record_ids.h"
#include "stop_table.h"
#include "typesetting.h"
#include <litryn/allocator.h>
#include <stdint.h>
#include <string.h>

/* The records of placed text, as glyph geometry and the text display give them, every number the
 * story's or the display's and every position the page's. Cluster, glyph, page and line indexes
 * are 32-bit, a representation width like the composition's (LITRYN_LINE_COMPOSE_NONE): geometry
 * refuses with LITRYN_ERROR_LIMIT past it. */
typedef struct litryn_glyph_geometry_cluster
{
    /* tracking_delta is justification's residual letter spacing; fixed_tracking the authored
     * `tracking` (LANGUAGE §6), after the glyphs of a left-to-right cluster and before those of
     * a right-to-left one, zero for its line's last tracked cluster. desired_word_space is a word
     * space's desired word spacing, after its glyphs, and desired_letter_spacing the desired letter
     * spacing it takes with the next cluster, placed as fixed_tracking is (litryn_desired_cluster).
     * Each is its own term. math_glue_delta is what inline maths' spaces in the cluster take in a
     * justified line (LANGUAGE "Maths"), its glyphs moved by litryn_math_glue_shift. */
    litryn_layout_unit inline_start, shape_advance, word_space_delta, tracking_delta,
        fixed_tracking, desired_word_space, desired_letter_spacing, inline_end;
    litryn_u32 source_cluster, page, line, visual_ordinal, first_glyph, glyph_count;
    bool suppressed, display_empty;
    litryn_layout_unit math_glue_delta;
} litryn_glyph_geometry_cluster;

typedef struct litryn_glyph_geometry_glyph
{
    litryn_typesetting_face face;
    litryn_layout_unit inline_origin, block_origin, inline_advance, block_advance;
    litryn_u64 horizontal_scale_numerator, horizontal_scale_denominator;
    litryn_u32 source_glyph, source_cluster, page, line, cluster, glyph;
} litryn_glyph_geometry_glyph;

/* How a turned glyph stands: `axes` are the images (a, b) of its inline
 * axis and (c, d) of its block axis, Q31.32: a rotation (t, n) on a path's rainbow and in a turned
 * table cell, another frame for a path's other effects (litryn_publishing_path_effect); `anchor`
 * is a point of its line unturned, its cluster's advance midpoint (its start plus half its
 * advance, truncated toward zero) on the line's anchor line, and `place` where that point stands.
 * Every point (x, y) of its cluster, unturned, stands at place + litryn_turn_apply(axes,
 * x - anchor x, y - anchor y): its glyphs' origins exactly, and its caret edges and cell
 * (OUTPUT, turned cells). All zero for an upright glyph; a stair's axes are the
 * identity. */
typedef struct litryn_glyph_turn
{
    litryn_layout_unit axes[4], place[2], anchor[2];
} litryn_glyph_turn;

/* A text-stroke's pen (LANGUAGE §5), by which its text's glyphs are stroked over their fill along
 * their outlines and its lines along their edges: `width` wide (materialized, positive; zero: none)
 * in page space, whatever the glyph's own scale or turn, joined by `join` (LITRYN_LINE_JOIN_*, a
 * miter limit of 4), in `color` (COLOR_SET | 0xRRGGBB), printing as `ink` says. All zero for none.
 */
typedef struct litryn_text_pen
{
    litryn_layout_unit width;
    litryn_u32 color;
    litryn_ink ink;
    unsigned char join;
} litryn_text_pen;

static inline bool litryn_text_pen_equal(const litryn_text_pen *a, const litryn_text_pen *b)
{
    return a->width == b->width && a->color == b->color && litryn_ink_equal(&a->ink, &b->ink) &&
           a->join == b->join;
}

/* What a run of draws shares, kept once in the view's draw styles rather than on every glyph. */
typedef struct litryn_text_draw_style
{
    litryn_quantity_length size; /* Exact semantic size plus its native materialization. */
    litryn_layout_unit materialized_size;
    litryn_u32 units_per_em;
    litryn_u32 color; /* COLOR_SET | 0xRRGGBB; zero paints black. */
    litryn_ink ink;   /* What `color` prints as (LANGUAGE §5); zero with it zero. */
    /* A turned glyph (on a path, in a turned table cell): how it stands (litryn_glyph_turn: the
     * images of its inline and block axes, Q31.32, and where its cluster's anchor stands); all
     * zero for an upright glyph. Paint reads the axes; editing reads all three. */
    litryn_layout_unit axes[4], place[2], anchor[2];
    litryn_text_pen pen; /* Its text-stroke's. */
    /* A gradient fill (LANGUAGE §5): its index plus one in the view's `gradients`, `color` and
     * `ink` its first stop; zero for a plain colour. Two styles of two displays are alike only
     * with the same index and equal gradients there. */
    litryn_u32 gradient;
    /* A glyph's own lean (LANGUAGE §6 `vertical-scale` and `slant`, never a maths glyph's): the
     * image (c, d) of its block axis before any turn, Q31.32, (-tan(slant) v, v) for a vertical
     * scale v, its inline axis staying (1, 0); all zero for none. Paint reads it through
     * litryn_text_draw_style_matrix; editing never does (its cells and carets stay upright). */
    litryn_layout_unit lean[2];
} litryn_text_draw_style;

typedef struct litryn_text_draw
{
    litryn_glyph_geometry_glyph geometry;
    litryn_u32 style; /* Index into the view's draw_styles. */
} litryn_text_draw;

typedef struct litryn_text_display_cluster
{
    litryn_glyph_geometry_cluster geometry;
    size_t logical_start;
    /* Its displayed bytes, within the view's display: what output offers to search and copy. */
    size_t text_start;
    /* 32-bit counts and mapping index, like the geometry's (refused past the width). */
    litryn_u32 logical_length, first_mapping, mapping_count, text_length;
    /* Final composition direction, not shaping or paragraph direction. These
     * detached layout facts grant no source/edit authority. */
    unsigned char level;
    litryn_typesetting_direction direction;
} litryn_text_display_cluster;

typedef enum litryn_text_rule_kind
{
    LITRYN_TEXT_RULE_STRIKE,
    LITRYN_TEXT_RULE_UNDERLINE,
    LITRYN_TEXT_RULE_OVERLINE
} litryn_text_rule_kind;

/* One line decoration span: visually adjacent decorated clusters on one line that share kind,
 * face, size and color. Extents are page-local and inline_start < inline_end. The backend derives
 * the stroke from the face's metrics; glyph draws are identical with or without the span. */
typedef struct litryn_text_rule
{
    size_t page, line;
    litryn_typesetting_face face;
    litryn_layout_unit inline_start, inline_end, baseline;
    litryn_layout_unit materialized_size;
    litryn_u32 units_per_em;
    litryn_text_rule_kind kind;
    litryn_u32 color; /* COLOR_SET | 0xRRGGBB; zero paints black. */
    litryn_ink ink;   /* What `color` prints as; zero with it zero. */
    /* A gradient paint (LANGUAGE §5), the text's or the line's own: its index plus one in the
     * view's `gradients`, spanning its line's frame as gradient text does, `color` and `ink` its
     * first stop; zero for one colour. */
    litryn_u32 gradient;
    /* A line's own width (line_set & 1) and offset from the baseline down to its centre
     * (line_set & 2), materialized; the face's where not set (LANGUAGE §5). A dashed line is
     * one rule per dash. */
    unsigned line_set;
    litryn_layout_unit line_width, line_offset;
    /* Its text's, stroking its edges over its fill (litryn_run_decorate says which rules have it),
     * in an ink that knocks out. */
    litryn_text_pen pen;
    /* line_set & LITRYN_TEXT_RULE_WHOLE: a maths rule, or an underline or overline the writers draw
     * whole, written `skip: false` or over a Han, Hiragana, Katakana, Bopomofo or Hangul run;
     * without it they cut it round each glyph's ink it crosses (LANGUAGE §5, src/text_svg.c
     * rule_keep). A strike is always whole. */
    /* A turned table cell's rule (litryn_glyph_geometry_line.turned): its line's turn
     * (litryn_glyph_turn), by which every point of its box above, unturned, stands at place +
     * axes(x - anchor x, y - anchor y) (litryn_turn_point), as its line's glyphs do: a whole
     * number of quarter turns, so the box stands turned as an exact rectangle. All zero upright. */
    litryn_layout_unit axes[4], place[2], anchor[2];
    /* A piece of a rule on a line bent onto a path: its cluster's part of
     * the rule, turned (axes, place, anchor) as that cluster's glyphs stand, whatever the path's
     * effect. Consecutive pieces of one line and paint that meet (litryn_text_rule_joins) are
     * drawn as one outline, each shared edge at the mean of its two images. */
    bool bent;
} litryn_text_rule;

/* Whether rule b continues rule a's outline: both pieces on a bent line (litryn_text_rule.bent),
 * of one line, kind, face, size and paint, b starting where a ends. */
static inline bool litryn_text_rule_joins(const litryn_text_rule *a, const litryn_text_rule *b)
{
    return a->bent && b->bent && a->page == b->page && a->line == b->line && a->kind == b->kind &&
           a->face.value == b->face.value && a->materialized_size == b->materialized_size &&
           a->units_per_em == b->units_per_em && a->baseline == b->baseline &&
           a->color == b->color && a->gradient == b->gradient && a->line_set == b->line_set &&
           a->line_width == b->line_width && a->line_offset == b->line_offset &&
           a->inline_end == b->inline_start && litryn_ink_equal(&a->ink, &b->ink) &&
           litryn_text_pen_equal(&a->pen, &b->pen);
}

/* Whether two rules stand turned alike (litryn_text_rule.axes, place, anchor, bent). */
static inline bool litryn_text_rule_turn_equal(const litryn_text_rule *a, const litryn_text_rule *b)
{
    if (a->bent != b->bent)
    {
        return false;
    }
    for (size_t i = 0; i < 4; ++i)
    {
        if (a->axes[i] != b->axes[i] ||
            (i < 2 && (a->place[i] != b->place[i] || a->anchor[i] != b->anchor[i])))
        {
            return false;
        }
    }
    return true;
}

/* Shape and paint of two rules, their gradient indices and placement
 * (page and line numbers) left for the caller's coordinate system. */
static inline bool litryn_text_rule_alike(const litryn_text_rule *x, const litryn_text_rule *y)
{
    return x->face.value == y->face.value && x->inline_start == y->inline_start &&
           x->inline_end == y->inline_end && x->baseline == y->baseline &&
           x->materialized_size == y->materialized_size && x->units_per_em == y->units_per_em &&
           x->kind == y->kind && x->color == y->color && litryn_ink_equal(&x->ink, &y->ink) &&
           x->line_set == y->line_set && x->line_width == y->line_width &&
           x->line_offset == y->line_offset && litryn_text_pen_equal(&x->pen, &y->pen) &&
           litryn_text_rule_turn_equal(x, y);
}

/* A logical byte range. The ranges struck, underlined or overlined are sorted, nonempty and
 * neither overlapping nor adjacent. Colours and lines begin with the same two fields. */
typedef struct litryn_text_span
{
    size_t logical_start, logical_length;
} litryn_text_span;

/* Coloured logical bytes of the text, sorted and not overlapping. Adjacent spans may differ. */
typedef struct litryn_text_display_color
{
    size_t logical_start, logical_length;
    litryn_u32 color;
    litryn_ink ink; /* What it prints as (LANGUAGE §5). */
    /* A gradient colour (LANGUAGE §5): its index plus one in the request's `gradients`, `color`
     * and `ink` its first stop; zero for a plain colour. */
    litryn_u32 gradient;
} litryn_text_display_color;

/* A text line's set bit for `skip: false` (LITRYN_TYPOGRAPHY_LINE_WHOLE), and a rule's
 * (litryn_text_rule.line_set) for one drawn whole. */
#define LITRYN_TEXT_RULE_WHOLE 16u

/* A text line (an underline, an overline or a strike) drawn as a line other than the face's in
 * the text's colour (LANGUAGE §5): logical bytes of the text, sorted and not overlapping;
 * adjacent spans differ. `color` is COLOR_SET | 0xRRGGBB, or zero for the text's; `width` (set &
 * 1) is the line's thickness and `offset` (set & 2) the distance from the baseline down to its
 * centre (negative above it), each the face's where not set; `dash` (set & 4) names
 * `dash_count` positive lengths in the request's `stops`, on and off alternately from each rule's
 * start, an odd list read twice: each dash is a rule of its own. A text-stroke is told alike, by
 * its colour, width and join. */
typedef struct litryn_text_display_line
{
    size_t logical_start, logical_length;
    litryn_u32 color;
    litryn_ink ink;
    unsigned set;
    litryn_quantity_length width, offset;
    size_t dash_count, dash;
    unsigned char join; /* A text-stroke's (set & 8); zero for a text line. */
    /* A text line's gradient paint (LANGUAGE §5): its index plus one in the request's
     * `gradients`, `color` its first stop; zero for one colour. */
    litryn_u32 gradient;
} litryn_text_display_line;

/* Whether two styles paint alike, their gradients aside (litryn_text_draw_style.gradient names one
 * by its place in a view). */
bool litryn_text_draw_style_alike(const litryn_text_draw_style *, const litryn_text_draw_style *);

/* Whether a glyph of this style stands turned (litryn_glyph_turn): its inline axis's image is
 * never zero then. */
static inline bool litryn_text_draw_style_turned(const litryn_text_draw_style *s)
{
    return s->axes[0] || s->axes[1];
}

/* The linear map a glyph of this style is painted through, as litryn_glyph_turn's axes (Q31.32,
 * the images (a, b) of its inline axis and (c, d) of its block axis): its turn's axes times its
 * lean, its turn's alone, or (1, 0, lean) upright. False, `out` untouched, for an upright glyph
 * without a lean, which is painted unmapped; LITRYN_ERROR_LIMIT in *status past Q31.32. */
bool litryn_text_draw_style_matrix(const litryn_text_draw_style *s, int64_t out[4],
                                   litryn_result *status);

/* The part of a turned glyph's block axis that is not the rotation of its inline axis:
 * (c + b, d - a), zero for a rotation (rainbow, a turned table cell). Paint streams write it only
 * where it is not zero. */
static inline void litryn_text_draw_style_shear(const litryn_text_draw_style *s, int64_t out[2])
{
    out[0] = s->axes[2] + s->axes[1];
    out[1] = s->axes[3] - s->axes[0];
}

/* Read the common fields without aliasing a colour or line as a span. */
static inline litryn_text_span litryn_text_span_at(const void *spans, size_t width, size_t i)
{
    litryn_text_span s;
    memcpy(&s, (const unsigned char *)spans + i * width, sizeof(s));
    return s;
}

/* The first of `count` spans of `width` bytes each, in text order and apart, that ends past byte
 * `at`: `count` for none. A span begins with its logical start and length, as colours, text lines
 * and strikes do. */
size_t litryn_text_span_past(const void *spans, size_t count, size_t width, size_t at);
/* The span over a composition cluster's first byte, a generated insertion's the byte before it, or
 * `count` for none. */
size_t litryn_text_span_over(const void *spans, size_t count, size_t width,
                             const litryn_line_compose_cluster *);

/* A run record (PUBLISHING "Run records and page views"): the clusters of at most LITRYN_RUN_LINES
 * consecutive composition lines of one paragraph with their text, and their glyphs with the styles
 * they are drawn in. It is the one record of these lines, which glyph geometry makes and every
 * page's view of them reads.
 *
 * It says the same wherever its lines stand and whatever stands before them. A line's positions
 * count from its own inline origin and baseline, its numbers from those its composition line begins
 * with (litryn_run_bases); how far these stand behind its run's its line says. A reader gives the
 * rest (litryn_run_place). Only a turned line's glyphs (on a path, in a turned table
 * cell) hold a place of their page, in their styles, and such a run is made for one layout.
 *
 * It is immutable once made but for its lines' names, reference counted and freed with its last
 * reference.
 *
 * Its records are packed losslessly: a value that would not fit keeps its cluster or draw whole
 * beside them (`wide_clusters`, `wide_draws`, relative as the packed ones are, no page or line in
 * them). Packing the same records gives the same bytes. */
enum
{
    /* Entries a record's face and scale tables hold at most; a draw using another is kept whole. */
    LITRYN_RUN_TABLE = 255
};

#define LITRYN_RUN_SUPPRESSED 1u
#define LITRYN_RUN_EMPTY 2u
#define LITRYN_RUN_SPACED 4u /* A cluster whose spacing terms are spacing record `extra`. */
#define LITRYN_RUN_PLACED 4u /* A draw that stands and advances as placing record `extra` says. */
#define LITRYN_RUN_WIDE 8u   /* Kept whole: wide cluster, or wide draw, `extra`. */
#define LITRYN_RUN_DIRECTION_SHIFT 4u

/* A cluster: its inline start 40 signed bits (128 inches either side of its line's origin), its
 * end the sum of its start, its shape's advance and its spacing terms, which are zero unless
 * SPACED; its ordinal its place among its line's. `line` is its line in the run, set in a wide
 * one too. */
typedef struct litryn_run_cluster
{
    litryn_u32 inline_start;
    int32_t shape_advance;
    litryn_u32 extra;
    uint16_t source_cluster, first_draw, first_mapping, text_start, text_length, logical_start,
        logical_length;
    unsigned char draw_count, mapping_count, level, flags, line;
    signed char inline_start_high;
} litryn_run_cluster;

/* A draw: it stands where its cluster starts, on the baseline, and advances as far as its
 * cluster's shape does, unless PLACED. Its source cluster is its cluster's; `style` counts the
 * run's styles. */
typedef struct litryn_run_draw
{
    litryn_u32 extra;
    uint16_t glyph, source_glyph, cluster, style;
    unsigned char face, scale, line, flags;
} litryn_run_draw;

typedef struct litryn_run_placing
{
    litryn_layout_unit inline_origin, block_origin, inline_advance, block_advance;
} litryn_run_placing;

typedef struct litryn_run_spacing
{
    litryn_layout_unit word_space_delta, tracking_delta, fixed_tracking, desired_word_space,
        desired_letter_spacing, math_glue_delta;
} litryn_run_spacing;

/* A line of a run: where its records stand among the run's; how far the numbers its composition
 * line begins with stand behind the run's (litryn_run_bases), zero for a line of no cluster; and
 * the styles its draws use, [first_style, last_style], both zero without draws. */
typedef struct litryn_run_line
{
    litryn_u32 first_cluster, cluster_count, first_draw, draw_count;
    int32_t source_cluster, source_glyph, mapping, text, logical;
    litryn_u32 first_style, last_style;
    litryn_u32 first_rule; /* In the run, up to the next line's, or the end. */
} litryn_run_line;

/* The rules of a run, in line order. Spans and any custom lines are
 * clipped like colours. Their cumulative ends are indexed by rule kind.
 * A dash handle belongs to one stop table. Keep its actual lengths too. */
typedef struct litryn_run_rule_counts
{
    size_t values, spans[3], lines[3], dashes;
} litryn_run_rule_counts;

typedef struct litryn_run_rules
{
    litryn_run_rule_counts count;
    const litryn_text_rule *values;
    const litryn_text_span *spans;
    const litryn_text_display_line *lines;
    const litryn_quantity_length *dashes;
} litryn_run_rules;

/* A digit read where the text is shown (litryn_text_digits): the byte it stands at, a zero in the
 * text, and the glyph that shows it. */
typedef struct litryn_run_digit
{
    size_t logical_start;
    litryn_u32 glyph;
    litryn_u32 shown; /* '0' to '9'. */
} litryn_run_digit;

/* How much more than its text says the glyph of the character at byte `logical_start` takes where a
 * list's marker is shown with its digits (litryn_typesetting_marker_place). */
typedef struct litryn_run_shift
{
    size_t logical_start;
    litryn_typesetting_place more;
} litryn_run_shift;

typedef struct litryn_run_record
{
    litryn_allocator allocator;
    size_t references, bytes;
    litryn_u32 line_count, cluster_count, draw_count, style_count;
    litryn_u32 placing_count, spacing_count, wide_cluster_count, wide_draw_count;
    litryn_u32 face_count, scale_count, use_count, color_count, stroke_count, digit_count;
    const litryn_run_line *lines;
    /* Optional. Each rule counts from the line's inline origin and baseline,
     * like a draw. Turns are in page space and belong to one layout. */
    const litryn_run_rules *rules;
    const litryn_run_cluster *clusters;
    const litryn_run_draw *draws;
    const litryn_text_draw_style *styles;
    const litryn_run_placing *placings;
    const litryn_run_spacing *spacings;
    const litryn_text_display_cluster *wide_clusters;
    const litryn_text_draw *wide_draws;
    const litryn_u64 *faces;  /* Face values. */
    const litryn_u64 *scales; /* Horizontal scales, numerator and denominator. */
    /* Each outline its draws use, once, in the order of first use: face << 32 | glyph, the face
     * without its role in its text (litryn_font_face_outlines); none (`unlisted`) when a face value
     * names a variable face's instance, which that packing cannot hold, and readers walk the draws
     * instead. */
    const litryn_u64 *uses;
    /* What its styles follow from besides its composition: the namespace its faces were found in
     * and the colours and text-strokes over its bytes (from the byte before them when they
     * continue a paragraph, `after`), clipped to them and counted from their start. And the digits
     * its glyphs show, counted from what its lines' logical text does (litryn_run_bases). A later
     * layout takes the record only where these hold (litryn_run_record_holds). */
    litryn_u64 resource_namespace;
    const litryn_run_digit *digits;
    const litryn_text_display_color *colors;
    const litryn_text_display_line *strokes;
    /* What each line's records are known by: lines of one name have equal ones, in the sense of
     * litryn_run_line_equal, in any layout of the session, even after their records are freed. A
     * number from the session's counter, given once by the layout that made the record; zero for
     * none, as in a layout without a counter and in a `single` record. */
    litryn_u64 *names;
    bool after, unlisted;
    /* Made for one layout, which no later one takes: a turned line's, or one with a gradient's
     * colour, which a record names by its place in a view. */
    bool single;
    /* The number of the run of its making its lines are, all of them (litryn_line_origin_run_id),
     * which no other lines have; zero for lines of none. */
    litryn_u64 run;
    /* Its first line's drop cap (`capped`), whose glyphs stand by where the line does: how far back
     * from its start edge, and how far below its baseline. */
    bool capped;
    litryn_layout_unit cap[2];
} litryn_run_record;

static inline size_t litryn_run_rules_before(const litryn_run_record *r, size_t line)
{
    return line < r->line_count ? r->lines[line].first_rule : r->rules ? r->rules->count.values : 0;
}

/* The numbers a composition line's records begin with: its first run's first cluster and glyph, its
 * first mapping, and where its displayed and its logical text start. A run's records count from
 * those of the first of its lines that holds a cluster. */
typedef struct litryn_run_bases
{
    size_t source_cluster, source_glyph, mapping, text, logical;
} litryn_run_bases;

/* Records count from local bases. Differences, including a negative distance stored on a
 * line, are modular in size_t until the reader adds the bases back. */
static inline litryn_run_bases litryn_run_line_bases(const litryn_run_line *l)
{
    return (litryn_run_bases){(size_t)l->source_cluster, (size_t)l->source_glyph,
                              (size_t)l->mapping, (size_t)l->text, (size_t)l->logical};
}

static inline litryn_run_bases litryn_run_bases_less(const litryn_run_bases *a,
                                                     const litryn_run_bases *b)
{
    return (litryn_run_bases){a->source_cluster - b->source_cluster,
                              a->source_glyph - b->source_glyph, a->mapping - b->mapping,
                              a->text - b->text, a->logical - b->logical};
}

static inline litryn_run_bases litryn_run_bases_add(const litryn_run_bases *a,
                                                    const litryn_run_bases *b)
{
    return (litryn_run_bases){a->source_cluster + b->source_cluster,
                              a->source_glyph + b->source_glyph, a->mapping + b->mapping,
                              a->text + b->text, a->logical + b->logical};
}

static inline bool litryn_run_bases_equal(const litryn_run_bases *a, const litryn_run_bases *b)
{
    return a->source_cluster == b->source_cluster && a->source_glyph == b->source_glyph &&
           a->mapping == b->mapping && a->text == b->text && a->logical == b->logical;
}

/* A run's, its lines composition lines [first, first + count): zero where none holds a cluster. */
litryn_run_bases litryn_run_bases_at(const litryn_line_compose_view *, size_t first, size_t count);

/* Where a reader finds a line of a run: the numbers of its page and line and of its first cluster
 * and draw, the number of the run's first style, its inline origin and baseline, and what the
 * run's records count from. */
typedef struct litryn_run_place
{
    size_t page, line, first_cluster, first_draw, first_style;
    litryn_layout_unit inline_origin, baseline;
    litryn_run_bases bases;
} litryn_run_place;

/* One kind of line drawn over text: the pieces it is over, and where it is drawn other than the
 * face's in the text's colour, how. */
typedef struct litryn_run_decoration
{
    const litryn_text_span *spans;
    size_t count;
    const litryn_text_display_line *lines;
    size_t line_count;
} litryn_run_decoration;

enum
{
    LITRYN_RUN_DECORATIONS = 3 /* By litryn_text_rule_kind. */
};

/* The spans over some of a paragraph's text that its glyphs and lines are drawn in, each list in
 * text order and apart: colours, text-strokes and each kind of line; and its digits read where it
 * is shown. */
typedef struct litryn_run_spans
{
    const litryn_run_digit *digits;
    size_t digit_count;
    const litryn_text_display_color *colors;
    size_t color_count;
    const litryn_text_display_line *strokes;
    size_t stroke_count;
    litryn_run_decoration decorations[LITRYN_RUN_DECORATIONS];
} litryn_run_spans;

/* Gives those over bytes [start, end) of a paragraph (litryn_line_compose_line.paragraph) and, as
 * far as they were read, over others of it, which last until it is asked again. */
typedef litryn_result (*litryn_run_spans_fn)(void *user, size_t paragraph, size_t start, size_t end,
                                             litryn_run_spans *out);

/* Gives those of a paragraph's characters that stand otherwise than they were composed, in order
 * and only of a list's marker; they last until it is asked again. */
typedef litryn_result (*litryn_run_shifts_fn)(void *user, size_t paragraph,
                                              const litryn_run_shift **out, size_t *count);

/* What a run's glyphs are painted in and checked against, borrowed: the font resources of a
 * display request, and its colours, text-strokes and lines where lines of it stand. */
typedef struct litryn_run_paint
{
    const litryn_font_resources *resources;
    litryn_u64 resource_namespace;
    litryn_run_spans_fn spans;   /* NULL: the text has none. */
    litryn_run_shifts_fn shifts; /* NULL: it has none. */
    void *spans_user;
    size_t gradient_count;
    const litryn_stop_table *stops;
    size_t rule_limit; /* The display's storage quota in rules. */
} litryn_run_paint;

/* The bytes of the text that lines of one paragraph are painted by, [from, to): theirs, and
 * `after`, the one before them, where the paragraph has one, whose paint what is inserted at a line
 * break takes. */
typedef struct litryn_run_bytes
{
    size_t from, to;
    bool after;
} litryn_run_bytes;

/* Those of composition lines [first, first + count), one or more. They need not be in text order.
 */
litryn_run_bytes litryn_run_bytes_of(const litryn_line_compose_view *, size_t first, size_t count);

/* The spans over `bytes`, of the paragraph composition line `line` is of. */
static inline litryn_result litryn_run_paint_spans(const litryn_run_paint *paint,
                                                   const litryn_line_compose_view *c, size_t line,
                                                   const litryn_run_bytes *bytes,
                                                   litryn_run_spans *out)
{
    *out = (litryn_run_spans){0};
    return paint->spans && bytes->from < bytes->to
               ? paint->spans(paint->spans_user, litryn_line_compose_line_at(c, line).paragraph,
                              bytes->from, bytes->to, out)
               : LITRYN_OK;
}

/* The distinct packed face and glyph pairs of a run or page, in order of first use. Begin
 * reserves room for at most 'most' additions. A key is nonzero (litryn_run_record.uses).
 * The two buffers are kept between lists. Initialize only the allocator. */
typedef struct litryn_run_uses
{
    litryn_allocator allocator;
    litryn_u64 *uses;
    /* In litryn_u64 words. The hash table until the list is final, then available for
     * packing clusters and draws in a run. */
    void *scratch;
    size_t use_room, scratch_room, slots, count;
} litryn_run_uses;

litryn_result litryn_run_uses_begin(litryn_run_uses *, size_t most);
void litryn_run_uses_add(litryn_run_uses *, litryn_u64 key);
void litryn_run_uses_release(litryn_run_uses *);

/* A run's records whole while a record is made of them, and the room for them, which a maker of
 * many keeps between them: zero but for its allocator until the first, given back by
 * litryn_run_scratch_release. */
typedef struct litryn_run_scratch
{
    litryn_allocator allocator;
    litryn_text_display_cluster *clusters;
    litryn_text_draw *draws;
    litryn_glyph_turn *turns; /* One a draw while `turned`; zero for an upright one. */
    litryn_text_draw_style *styles;
    litryn_text_display_color *colors;
    litryn_text_display_line *strokes;
    litryn_run_digit *digits;
    litryn_text_rule *rules;
    litryn_text_span *spans;
    litryn_text_display_line *rule_lines;
    litryn_quantity_length *dashes;
    litryn_run_rule_counts count;
    size_t rule_room, span_room, rule_line_room, dash_room;
    litryn_run_uses uses;
    size_t cluster_room, draw_room, turn_room, style_room, color_room, stroke_room, digit_room;
    size_t cluster_count, draw_count, style_count, color_count, stroke_count, digit_count,
        line_count;
    litryn_run_line lines[LITRYN_RUN_LINES];
    litryn_u64 resource_namespace;
    bool turned, after, unlisted, single;
} litryn_run_scratch;

/* Draw a line's rules after its clusters are known. Only a new run does
 * this work. The line and all coordinates are local to the run. */
litryn_result litryn_run_decorate(litryn_run_scratch *, const litryn_line_compose_view *,
                                  const litryn_run_paint *, const litryn_run_spans *, size_t index,
                                  size_t source_cluster, bool objects, size_t budget);
/* The pen of a text-stroke on text set at `size`, by which its width's em part is measured. */
litryn_result litryn_run_pen(const litryn_text_display_line *stroke, litryn_quantity_length size,
                             litryn_text_pen *out);
litryn_result litryn_run_put_rule(litryn_run_scratch *, const litryn_text_rule *, size_t budget);

void litryn_run_scratch_release(litryn_run_scratch *);
/* Begins another run in the scratch, its room kept. */
void litryn_run_scratch_begin(litryn_run_scratch *, bool turned);
/* Begins another line in it, at most LITRYN_RUN_LINES, with room for these many more clusters and
 * draws. The caller appends their `geometry` (and turns) in visual order, a cluster's glyphs
 * together: every position counted from the line's inline origin and baseline, a cluster's first
 * glyph and a glyph's cluster from the line's first ones, its page and line zero, its source
 * cluster and glyph the composition's; then litryn_run_scratch_end_line. */
litryn_result litryn_run_scratch_begin_line(litryn_run_scratch *, size_t clusters, size_t draws);
void litryn_run_scratch_end_line(litryn_run_scratch *);

/* The record, with one reference, of the scratch's lines, which are composition lines [first, + as
 * many): each cluster given its text, each draw its style, both checked against the composition
 * and, with `paint` (NULL: no colours or strokes, and the fonts not asked), against the fonts. A
 * failure makes nothing. */
litryn_result litryn_run_record_make(litryn_allocator, const litryn_line_compose_view *,
                                     size_t first, const litryn_run_paint *paint, size_t budget,
                                     litryn_run_scratch *, litryn_run_record **out);
/* The record of the scratch's records as they are, their texts, styles and key with them, their
 * numbers counted from their lines'. */
litryn_result litryn_run_record_pack(litryn_allocator, litryn_run_scratch *,
                                     litryn_run_record **out);
/* The glyph that draws `glyph` of a composition's cluster: its digit's, where one is shown there.
 */
litryn_result litryn_run_glyph(const litryn_run_spans *, const litryn_line_compose_cluster *,
                               litryn_u32 glyph, litryn_u32 *out);
/* Under verification, check one draw against its current cluster, including its fill, stroke,
 * maths size and turn. Lines outside the page may have changed since its record was made. */
litryn_result litryn_run_check_style(const litryn_run_paint *, const litryn_run_spans *,
                                     const litryn_line_compose_run *,
                                     const litryn_line_compose_cluster *, litryn_u32 flags,
                                     const litryn_glyph_turn *, const litryn_text_draw_style *);
/* Whether a record made of the same lines in an earlier layout is the one `paint` gives them where
 * they stand now, from composition line `first` on. */
bool litryn_run_record_holds(const litryn_run_record *, const litryn_line_compose_view *,
                             size_t first, const litryn_run_paint *paint);
/* What cluster i of the run shows where it is a digit read where the text is shown, '0' to '9';
 * zero for any other. */
unsigned char litryn_run_shown(const litryn_run_record *, size_t i);
/* Whether two records say the same, their lines' names aside. */
bool litryn_run_record_equal(const litryn_run_record *, const litryn_run_record *);
/* Whether line i of a and line j of b have the same clusters and draws, in like styles and the same
 * fonts: never for a line of a `single` record. */
bool litryn_run_line_equal(const litryn_run_record *a, size_t i, const litryn_run_record *b,
                           size_t j);
/* Another reference, and one less: the last frees the record. NULL is ignored. */
void litryn_run_record_hold(const litryn_run_record *);
void litryn_run_record_drop(const litryn_run_record *);

/* Cluster i of the run (of its `cluster_count`), relative: its line's own numbers and positions. */
static inline litryn_text_display_cluster litryn_run_cluster_own(const litryn_run_record *r,
                                                                 size_t i)
{
    const litryn_run_cluster *p = &r->clusters[i];
    if (p->flags & LITRYN_RUN_WIDE)
    {
        return r->wide_clusters[p->extra];
    }
    const litryn_layout_unit start =
        (litryn_layout_unit)p->inline_start_high * INT64_C(4294967296) +
        (litryn_layout_unit)p->inline_start;
    litryn_text_display_cluster c = {
        .geometry = {.inline_start = start,
                     .shape_advance = p->shape_advance,
                     .inline_end = start + p->shape_advance,
                     .source_cluster = p->source_cluster,
                     .visual_ordinal = (litryn_u32)(i - r->lines[p->line].first_cluster),
                     .first_glyph = p->first_draw,
                     .glyph_count = p->draw_count,
                     .suppressed = (p->flags & LITRYN_RUN_SUPPRESSED) != 0,
                     .display_empty = (p->flags & LITRYN_RUN_EMPTY) != 0},
        .logical_start = p->logical_start,
        .text_start = p->text_start,
        .logical_length = p->logical_length,
        .first_mapping = p->first_mapping,
        .mapping_count = p->mapping_count,
        .text_length = p->text_length,
        .level = p->level,
        .direction = (litryn_typesetting_direction)(p->flags >> LITRYN_RUN_DIRECTION_SHIFT & 3u)};
    if (p->flags & LITRYN_RUN_SPACED)
    {
        const litryn_run_spacing *s = &r->spacings[p->extra];
        c.geometry.word_space_delta = s->word_space_delta;
        c.geometry.tracking_delta = s->tracking_delta;
        c.geometry.fixed_tracking = s->fixed_tracking;
        c.geometry.desired_word_space = s->desired_word_space;
        c.geometry.desired_letter_spacing = s->desired_letter_spacing;
        c.geometry.math_glue_delta = s->math_glue_delta;
        c.geometry.inline_end += s->word_space_delta + s->tracking_delta + s->fixed_tracking +
                                 s->desired_word_space + s->desired_letter_spacing +
                                 s->math_glue_delta;
    }
    return c;
}

/* Draw i of the run, as litryn_run_cluster_own gives a cluster, its style the run's. */
static inline litryn_text_draw litryn_run_draw_own(const litryn_run_record *r, size_t i)
{
    const litryn_run_draw *p = &r->draws[i];
    if (p->flags & LITRYN_RUN_WIDE)
    {
        return r->wide_draws[p->extra];
    }
    /* A wide cluster's draws are placed ones. */
    const litryn_run_cluster *k =
        &r->clusters[(size_t)r->lines[p->line].first_cluster + p->cluster];
    litryn_text_draw d = {
        .geometry = {.face = {r->faces[p->face]},
                     .horizontal_scale_numerator = r->scales[2u * (size_t)p->scale],
                     .horizontal_scale_denominator = r->scales[2u * (size_t)p->scale + 1],
                     .source_glyph = p->source_glyph,
                     .source_cluster = k->flags & LITRYN_RUN_WIDE
                                           ? r->wide_clusters[k->extra].geometry.source_cluster
                                           : k->source_cluster,
                     .cluster = p->cluster,
                     .glyph = p->glyph},
        .style = p->style};
    if (p->flags & LITRYN_RUN_PLACED)
    {
        const litryn_run_placing *at = &r->placings[p->extra];
        d.geometry.inline_origin = at->inline_origin;
        d.geometry.block_origin = at->block_origin;
        d.geometry.inline_advance = at->inline_advance;
        d.geometry.block_advance = at->block_advance;
    }
    else
    {
        d.geometry.inline_origin = (litryn_layout_unit)k->inline_start_high * INT64_C(4294967296) +
                                   (litryn_layout_unit)k->inline_start;
        d.geometry.inline_advance = k->shape_advance;
    }
    return d;
}

/* Cluster k and draw k of line `line` of the run as a reader finds it, its numbers and positions
 * those `at` gives. */
static inline litryn_text_display_cluster
litryn_run_cluster_at(const litryn_run_record *r, size_t line, size_t k, const litryn_run_place *at)
{
    const litryn_run_line *l = &r->lines[line];
    litryn_text_display_cluster c = litryn_run_cluster_own(r, l->first_cluster + k);
    /* Modular: each sum is a number the record was made from, so it fits its field again. */
    c.geometry.source_cluster +=
        (litryn_u32)at->bases.source_cluster + (litryn_u32)l->source_cluster;
    c.geometry.first_glyph += (litryn_u32)at->first_draw;
    c.geometry.page = (litryn_u32)at->page;
    c.geometry.line = (litryn_u32)at->line;
    c.geometry.inline_start += at->inline_origin;
    c.geometry.inline_end += at->inline_origin;
    c.first_mapping += (litryn_u32)at->bases.mapping + (litryn_u32)l->mapping;
    c.text_start += at->bases.text + (size_t)l->text;
    c.logical_start += at->bases.logical + (size_t)l->logical;
    return c;
}

static inline litryn_text_draw litryn_run_draw_at(const litryn_run_record *r, size_t line, size_t k,
                                                  const litryn_run_place *at)
{
    const litryn_run_line *l = &r->lines[line];
    litryn_text_draw d = litryn_run_draw_own(r, l->first_draw + k);
    d.geometry.source_glyph += (litryn_u32)at->bases.source_glyph + (litryn_u32)l->source_glyph;
    d.geometry.source_cluster +=
        (litryn_u32)at->bases.source_cluster + (litryn_u32)l->source_cluster;
    d.geometry.page = (litryn_u32)at->page;
    d.geometry.line = (litryn_u32)at->line;
    d.geometry.cluster += (litryn_u32)at->first_cluster;
    d.geometry.inline_origin += at->inline_origin;
    d.geometry.block_origin += at->baseline;
    d.style += (litryn_u32)at->first_style;
    return d;
}

/* How a glyph of this style stands turned; zero for an upright one. */
static inline litryn_glyph_turn litryn_text_draw_style_turn(const litryn_text_draw_style *s)
{
    return (litryn_glyph_turn){{s->axes[0], s->axes[1], s->axes[2], s->axes[3]},
                               {s->place[0], s->place[1]},
                               {s->anchor[0], s->anchor[1]}};
}
#endif
