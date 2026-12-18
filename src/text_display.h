#ifndef LITRYN_TEXT_DISPLAY_H
#define LITRYN_TEXT_DISPLAY_H
#include "font_resources.h"
#include "glyph_geometry.h"
#include "gradient.h"
#include "ink.h"
#include "page_box.h"
#include "stop_table.h"

#include <limits.h>
#include <stdint.h>

/* Portable capture; no backend, VM, file or font-selection interfaces. */
typedef struct litryn_text_display litryn_text_display;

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
    /* A text-stroke (LANGUAGE §5): its outline stroked over its fill by a pen `stroke_width`
     * wide (materialized, positive; zero: no stroke) in page space, whatever the glyph's own scale
     * or turn, joined by `stroke_join` (LITRYN_LINE_JOIN_*, a miter limit of 4), in
     * `stroke_color` (COLOR_SET | 0xRRGGBB), printing as `stroke_ink` says. All zero without. */
    litryn_layout_unit stroke_width;
    litryn_u32 stroke_color;
    litryn_ink stroke_ink;
    unsigned char stroke_join;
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
    /* line_set & LITRYN_TEXT_RULE_WHOLE: an underline or overline the writers draw whole, written
     * `skip: false` or over a Han, Hiragana, Katakana, Bopomofo or Hangul run; without it they
     * cut it round each glyph's ink it crosses (LANGUAGE §5, litryn_text_svg_rule_keep). A
     * strike is always whole. */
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
           a->inline_end == b->inline_start && a->ink.space == b->ink.space &&
           a->ink.flags == b->ink.flags && a->ink.spot == b->ink.spot &&
           a->ink.value[0] == b->ink.value[0] && a->ink.value[1] == b->ink.value[1] &&
           a->ink.value[2] == b->ink.value[2] && a->ink.value[3] == b->ink.value[3];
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

typedef struct litryn_text_display_limits
{
    size_t pages, lines, clusters, glyphs, mappings, bytes, storage_bytes;
} litryn_text_display_limits;

/* Struck result-global logical bytes. Requests list them sorted, nonempty and
 * neither overlapping nor adjacent; capture holds no typography reference. */
typedef struct litryn_text_display_strike
{
    size_t logical_start, logical_length;
} litryn_text_display_strike;

/* Colored result-global logical bytes, sorted and not overlapping. Adjacent spans may differ. */
typedef struct litryn_text_display_color
{
    size_t logical_start, logical_length;
    litryn_u32 color;
    litryn_ink ink; /* What it prints as (LANGUAGE §5). */
    /* A gradient colour (LANGUAGE §5): its index plus one in the request's `gradients`, `color`
     * and `ink` its first stop; zero for a plain colour. */
    litryn_u32 gradient;
} litryn_text_display_color;

/* A text line (an underline, an overline or a strike) drawn as a line other than the face's in
 * the text's colour (LANGUAGE §5): result-global logical bytes, sorted and not overlapping;
 * adjacent spans differ. `color` is COLOR_SET | 0xRRGGBB, or zero for the text's; `width` (set &
 * 1) is the line's thickness and `offset` (set & 2) the distance from the baseline down to its
 * centre (negative above it), each the face's where not set; `dash` (set & 4) names
 * `dash_count` positive lengths in the request's `stops`, on and off alternately from each rule's
 * start, an odd list read twice: each dash is a rule of its own. */
/* A text line's set bit for `skip: false` (LITRYN_TYPOGRAPHY_LINE_WHOLE), and a rule's
 * (litryn_text_rule.line_set) for an underline or overline drawn whole. */
#define LITRYN_TEXT_RULE_WHOLE 16u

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

typedef struct litryn_text_display_local
{
    size_t paragraph, count; /* The paragraphs [paragraph, paragraph + count) changed. */
    /* Their lines, which were lines_was in the plan generation's display: a page after them stands
     * where its lines stood moved by the difference. */
    size_t lines, lines_was;
    /* The first `edited` of them the edit made; a line of a later one placed from its plan is
     * compared with the line it was if its paragraph kept its lines, at its index moved alike. */
    size_t edited;
    litryn_u64 plan_generation;
} litryn_text_display_local;

typedef struct litryn_text_display_request
{
    const litryn_glyph_geometry_result *geometry;
    litryn_font_resources *resources;
    litryn_u64 resource_namespace, publication;
    litryn_layout_unit inline_measure; /* Positive uniform width; zero for frame flow. */
    litryn_text_display_limits limits;
    const litryn_page_box *page;               /* Optional uniform source-page prototype. */
    const litryn_text_display_strike *strikes; /* Optional; borrowed for the call. */
    size_t strike_count;
    const litryn_text_display_strike *underlines, *overlines; /* The same shape as strikes. */
    size_t underline_count, overline_count;
    /* Optional, by litryn_text_rule_kind: each kind's lines, within its spans above. */
    const litryn_text_display_line *rule_lines[3];
    size_t rule_line_counts[3];
    const litryn_text_display_color *colors;
    size_t color_count;
    /* Optional: text-strokes (LANGUAGE §5) as lines, sorted and not overlapping, each its
     * colour resolved (never zero) and its ink how it prints; its width where set & 1, else 1pt,
     * and its join where set & 8. Capture puts each glyph's into its draw style. */
    const litryn_text_display_line *strokes;
    size_t stroke_count;
    /* Optional, borrowed for the call: the gradients the colour spans and text lines name (their
     * `gradient` less one); the display keeps a copy, its view's. */
    const litryn_gradient *gradients;
    size_t gradient_count;
    /* Borrowed for the call: the lists its lines' dashes and its gradients' stops name; NULL when
     * none has one. */
    const litryn_stop_table *stops;
    /* Optional, per input paragraph: litryn_paragraph_optimizer_paragraph.identity. A page whose
     * lines all have a nonzero identity has a signature (see the view). */
    const litryn_u64 *paragraph_identities;
    size_t paragraph_identity_count;
    /* Optional, borrowed for the call: the same story's last display, whose pages this one's are
     * matched to by signature. */
    const litryn_text_display *previous;
    /* Optional: the signer glyph geometry called for this display's pages. Capture takes its
     * signatures and matches, and fills each page geometry reused (glyph_geometry_view.reused)
     * from the previous display's matched page. */
    struct litryn_text_display_signer *signer;
    /* Allocates the page chunks, which a later display may share: a matched page whose records
     * equal the previous display's page references its chunk. It must outlive every display that
     * may reference them. Zero: the capture's allocator, and no chunk is shared. */
    litryn_allocator records;
    /* Check every matched page's records against the composition even when the composition's
     * patch proves them (litryn_line_compose_patch); a difference refuses the capture. */
    bool verify;
    /* The plan store's generation plus one (litryn_paragraph_reuse_generation) whose lines this
     * display's are, zero for none: the view keeps it for the next display's `local`. */
    litryn_u64 plan_generation;
    /* Optional, with `previous`: every paragraph but `paragraph` composed and placed as the plan
     * store's generation `plan_generation` (plus one) placed it (litryn_paragraph_splice taken).
     * A page of no line of that paragraph, whose page and frame boxes are the previous display's
     * page at its index, is then that page: the signer takes its signature unsigned (with
     * `verify`, signs it and refuses a difference). */
    const struct litryn_text_display_local *local;
    /* Optional: only pages [0, exact_pages) are captured; every later page is pending
     * (PUBLISHING "Pending pages"): its lines are placed but hold no records, and no later display
     * takes anything from it. Zero, or the page count or more: every page. */
    size_t exact_pages;
    /* Optional, with exact_pages, for a paged text (not framed): the exact pages are a set, not a
     * prefix (PUBLISHING "Pending pages"): the window [exact_from, exact_pages), each exact
     * source's page, with the page after it where the source stands on its page's last line, and
     * each page taken whole from an exact page of the previous display; every other page is
     * pending. */
    bool exact_set;
    size_t exact_from;
    /* With exact_set: pages [0, exact_prefix) are exact too, as a completion's batch asks. */
    size_t exact_prefix;
    /* Optional, with exact_set: the pending pages before exact_pages, given rather than decided
     * (page_count flags), as an oracle stops where another display stopped
     * (litryn_text_display_view.pending). */
    const bool *exact_pending;
    /* Optional, with exact_pages: byte offsets of the caller's own Source (authored entry 0), the
     * edit's end and the caret's ends, each of whose page is exact too: the furthest page of a line
     * holding its logical position (an offset in markup takes the text before it). An offset
     * outside this text's own origins adds none. */
    const size_t *exact_sources;
    size_t exact_source_count;
    /* With exact_set: the last 2 * exact_spans sources are pairs, a selection's two ends, every
     * page between whose pages is exact too (PUBLISHING "Pending pages"). */
    size_t exact_spans;
    /* With exact_sources: a later text's stop reads this one's (litryn_text_display_view
     * .sources_exact), so they are found even when every page is exact; otherwise only while some
     * page would be pending. */
    bool sources_read_later;
} litryn_text_display_request;

/* Signs each page as glyph geometry places it (pass litryn_text_display_sign_page as the geometry
 * request's reuse, with the signer as its user) and names a previous page with an equal
 * signature, whose clusters and glyphs the display then takes instead of geometry building them.
 * The request is everything but geometry and signer, borrowed until capture; first_lines holds
 * each paragraph's first composition line; flow is the frame flow, NULL for uniform pages. */
typedef struct litryn_text_display_signer litryn_text_display_signer;
litryn_result litryn_text_display_signer_create(litryn_allocator,
                                                const litryn_text_display_request *,
                                                const size_t *first_lines,
                                                const litryn_publishing_flow_result *flow,
                                                size_t pages, litryn_text_display_signer **);
void litryn_text_display_signer_destroy(litryn_text_display_signer *);
/* The request the signer borrows, moved to `q` (the same request's values, kept elsewhere), and
 * the flow it read read again (litryn_publishing_flow_rebind); NULL keeps it. */
litryn_result litryn_text_display_signer_rebind(litryn_text_display_signer *,
                                                const litryn_text_display_request *q,
                                                const litryn_publishing_flow_result *flow);
litryn_result litryn_text_display_sign_page(void *user, size_t page,
                                            const litryn_glyph_geometry_page *,
                                            const litryn_glyph_geometry_line *,
                                            size_t *previous_page,
                                            const litryn_glyph_geometry_line **previous_lines);
/* The geometry request's take, with the same signer: with the request's `local`, a page holding no
 * line of the edited paragraphs, with the counts and box of the plan generation's page at its
 * index, is that page (exact or pending there, signed or left unsigned): its lines are taken from
 * there, its records named as reuse would name them, and its signatures copied unsigned in page
 * order (litryn_text_display_took_page). With `verify` its lines and the page it would take are
 * named, for geometry to compare with those it places and for the stop, and it is signed as any
 * page. Asked ahead of the pages signed. */
litryn_result litryn_text_display_take_page(void *user, size_t page,
                                            const litryn_glyph_geometry_page *,
                                            const size_t (*ranges)[2], size_t count,
                                            size_t *previous_page,
                                            const litryn_glyph_geometry_line **previous);
/* Whether the geometry may leave a page past its stop undecided (litryn_text_display_defer_page):
 * the request's `local` holds, so the edit is its paragraphs' and every page it left in step is one
 * take_page takes. Without it only signing says which pages an edit left as they stood (any
 * decoration, colour or rule may have changed), so every page is decided, signed in order, before
 * the stop. */
bool litryn_text_display_signer_defers(const litryn_text_display_signer *);
/* The geometry request's took: the signatures of the page take named, copied in page order. */
litryn_result litryn_text_display_took_page(void *user, size_t page,
                                            const litryn_glyph_geometry_page *,
                                            const litryn_glyph_geometry_line *);
/* The geometry request's defer: a page left pending has its lines signed and is itself left
 * unsigned (an empty signature, matching nothing), until litryn_text_display_sign_deferred, the
 * geometry request's late, signs it as it is built and names a previous page as sign_page does. */
litryn_result litryn_text_display_defer_page(void *user, size_t page,
                                             const litryn_glyph_geometry_page *,
                                             const litryn_glyph_geometry_line *);
litryn_result litryn_text_display_sign_deferred(void *user, size_t page,
                                                const litryn_glyph_geometry_page *,
                                                const litryn_glyph_geometry_line *,
                                                size_t *previous_page,
                                                const litryn_glyph_geometry_line **previous_lines);
/* Signs each page `geometry` has built that the signer holds unsigned: one taken from a page the
 * display it reads left unsigned, which is unsigned too until it is built (a page the geometry left
 * undecided is signed by sign_deferred as it is built). Before a capture with the signer. */
litryn_result litryn_text_display_sign_built(litryn_text_display_signer *,
                                             const litryn_glyph_geometry_result *geometry);
/* The geometry request's reuse_line, with the same signer: signing a page also signs each of its
 * lines; on a page that matched nothing, a line whose signature equals a line of the previous
 * display names it, and the display takes its clusters and glyphs, translated. */
litryn_result litryn_text_display_sign_line(void *user, size_t line,
                                            const litryn_glyph_geometry_line *,
                                            size_t *previous_line,
                                            const litryn_glyph_geometry_line **previous);

/* One page's clusters, draws and their styles, kept in a page chunk (PUBLISHING
 * "Proportionate updates"): immutable once built, freed with its last reference. The records keep
 * their types, but in a chunk their numbers are relative to the page: a cluster's source_cluster,
 * line, first_glyph, first_mapping, text_start and logical_start, and a draw's source_glyph,
 * source_cluster, line, cluster and style; page is zero. The page's entry here holds the bases
 * that make them global (litryn_text_display_page_cluster and _draw). The page's styles are the
 * range of the display's style numbers its draws use, from first_style. */
typedef struct litryn_text_display_chunk litryn_text_display_chunk;

/* A cluster as a page chunk keeps it (litryn_text_display_unpack_cluster): its numbers relative to
 * the page as above; its inline start a 40-bit signed number (high byte and low word: 128 inches
 * either side of the paper's origin), its width and shape advance 32-bit (under half an inch
 * across); its line, ordinal and counts 16-bit. Its spacing terms (word space, tracking, fixed
 * tracking, desired spacing, maths glue), zero for most clusters, are the chunk's spacing record
 * `extra` when SPACING; a cluster any of whose values would not fit is kept whole, the chunk's
 * wide cluster `extra` (WIDE). */
typedef struct litryn_text_display_packed_cluster
{
    litryn_u32 inline_start;
    int32_t width, shape_advance;
    litryn_u32 source_cluster, first_glyph, text_start, logical_start, first_mapping, extra;
    uint16_t line, visual_ordinal, glyph_count, logical_length, text_length, mapping_count;
    signed char inline_start_high;
    unsigned char flags, level, direction;
} litryn_text_display_packed_cluster;

#define LITRYN_TEXT_DISPLAY_PACKED_SUPPRESSED 1u
#define LITRYN_TEXT_DISPLAY_PACKED_EMPTY 2u
#define LITRYN_TEXT_DISPLAY_PACKED_SPACING 4u
#define LITRYN_TEXT_DISPLAY_PACKED_WIDE 8u

typedef struct litryn_text_display_spacing
{
    litryn_layout_unit word_space_delta, tracking_delta, fixed_tracking, desired_word_space,
        desired_letter_spacing, math_glue_delta;
} litryn_text_display_spacing;

/* A draw as a page chunk keeps it: its numbers relative to the page; its origins 40-bit signed
 * numbers, its advances 32-bit; its line and style 16-bit; its face and horizontal scale entries
 * of the chunk's faces and scales. A draw any of whose values would not fit is kept whole: face
 * is then LITRYN_TEXT_DISPLAY_WIDE_DRAW and glyph the chunk's wide draw. */
typedef struct litryn_text_display_packed_draw
{
    litryn_u32 inline_origin, block_origin;
    int32_t inline_advance, block_advance;
    litryn_u32 source_glyph, source_cluster, cluster, glyph;
    uint16_t line, style;
    unsigned char face, scale;
    signed char inline_origin_high, block_origin_high;
} litryn_text_display_packed_draw;

#define LITRYN_TEXT_DISPLAY_WIDE_DRAW UCHAR_MAX
/* The faces, and the scales, a chunk lists at most: a draw using another is kept whole. */
#define LITRYN_TEXT_DISPLAY_CHUNK_FACES 255u

/* A 40-bit signed number kept as its high byte and low word. */
static inline litryn_layout_unit litryn_text_display_wide40(signed char high, litryn_u32 low)
{
    return (litryn_layout_unit)high * INT64_C(4294967296) + (litryn_layout_unit)low;
}

/* A range of another page's chunk standing for records [first_cluster, + cluster_count) and
 * [first_draw, + draw_count) of a page whose lines moved (PUBLISHING
 * "Proportionate updates"): its records, each page-relative number moved by these differences
 * (modular) and its positions by x and y, are exactly what a chunk of this page's own would hold.
 */
/* The least numbers of a run of records (litryn_text_display_page_records' bases): source cluster,
 * source glyph, mapping, text and logical start, and the first and last style of its draws when
 * drawn. known: read (litryn_text_display_view.line_least). */
typedef struct litryn_text_display_line_least
{
    size_t source_cluster, source_glyph, mapping, text, logical, first_style, last_style;
    bool drawn, known;
} litryn_text_display_line_least;

typedef struct litryn_text_display_piece
{
    const litryn_text_display_chunk *source; /* Whose records these are; NULL: the page's own. */
    const litryn_text_display_packed_cluster *clusters;
    const litryn_text_display_packed_draw *draws;
    size_t first_cluster, cluster_count, first_draw, draw_count;
    litryn_u32 line, source_cluster, source_glyph, glyph, mapping, cluster, style;
    size_t text, logical;
    litryn_layout_unit x, y;
} litryn_text_display_piece;

typedef struct litryn_text_display_page_records
{
    const litryn_text_display_chunk *chunk;
    /* The chunk's records; NULL when the chunk is pieces. Without a chunk (a merged view's page),
     * wide_clusters and wide_draws hold its records instead, every number global. */
    const litryn_text_display_packed_cluster *clusters;
    const litryn_text_display_packed_draw *draws;
    const litryn_text_display_cluster *wide_clusters;
    const litryn_text_draw *wide_draws;
    const litryn_text_draw_style *styles;
    /* A chunk of moved lines' ranges of other pages' chunks, read through these pieces. */
    const litryn_text_display_piece *pieces;
    size_t piece_count;
    size_t cluster_count, draw_count, style_count;
    /* Where the page's records stand in the display: the numbers of its first ones. */
    size_t page, first_cluster, first_draw, first_style;
    /* What its records' numbers are relative to: in a chunk, the first numbers above and the
     * smallest of the rest; zero where the records are global already (a merged view). */
    size_t cluster_base, draw_base, style_base;
    size_t line, source_cluster, source_glyph, mapping, text, logical;
    /* Its faces and glyphs in first-use order when they are another page's whole (a merged view's
     * page holding one page's lines in order), else NULL (litryn_text_display_page_glyphs). */
    const litryn_u64 *uses;
    size_t use_count;
} litryn_text_display_page_records;

/* Whether the page's records are a chunk whose clusters' lines, and whose draws' lines, never
 * decrease in record order: then a run of them whose first and last name one line all name it.
 * Fixed when the chunk is built. */
bool litryn_text_display_lines_ascending(const litryn_text_display_page_records *);
/* The page's faces and glyphs, each once in the order its draws first use them, as
 * face << 32 | glyph, when its records are a chunk (fixed when the chunk is built) or another
 * page's whole (`uses`); false otherwise. */
bool litryn_text_display_page_glyphs(const litryn_text_display_page_records *,
                                     const litryn_u64 **uses, size_t *count);

/* The end of a turned line with no text of its own (litryn_text_display_line_end). */
typedef struct litryn_text_line_end
{
    litryn_layout_unit inline_at; /* Along the line unturned. */
    litryn_glyph_turn turn;
} litryn_text_line_end;

typedef struct litryn_text_display_view
{
    litryn_u64 publication, resource_namespace;
    litryn_layout_unit inline_measure;
    const litryn_font_resources *resources;
    const litryn_glyph_geometry_page *pages;
    size_t page_count;
    const litryn_page_box *page_boxes;
    const litryn_glyph_geometry_line *lines;
    size_t line_count;
    /* The geometry's, in line order: how each turned line holding no cluster stands. */
    const litryn_glyph_line_turn *empty_turns;
    size_t empty_turn_count;
    /* Per page: its clusters, draws and styles (read them through the functions below). */
    const litryn_text_display_page_records *page_records;
    size_t cluster_count;
    size_t draw_count;
    size_t draw_style_count;       /* Consecutive draws of one run share one. */
    const litryn_text_rule *rules; /* Ordered by line, then visual position. */
    size_t rule_count;
    /* The gradients draw styles fill with (litryn_text_draw_style.gradient), the request's, their
     * stops held in `stops`, the display's own lists. */
    const litryn_gradient *gradients;
    size_t gradient_count;
    const litryn_stop_table *stops;
    const litryn_line_compose_mapping *mappings;
    size_t mapping_count;
    const unsigned char *display;
    size_t display_length;
    size_t storage_bytes;
    /* Frame geometry is already paper-local. Source-order -> paint-line index;
     * NULL in uniform pagination, where the two orders are identical. */
    const size_t *source_lines;
    /* Original publishing frame index per paint line; no geometry-based inference. */
    const size_t *line_frames;
    /* Framed only, indexed by paint line. Each order is the line's reading ordinal; in a stopped
     * display an exact line's is its rank among the exact lines' (PUBLISHING "Pending pages"). */
    const litryn_line_box *line_boxes;
    /* With a split paragraph's lines in lanes, whose line boxes are their lanes'
     * (litryn_publishing_ flow_line), each line's column box, indexed alike; else NULL: the line
     * boxes are columns. */
    const litryn_line_box *line_columns;
    bool framed, overset;
    /* Each page's signature, bytes [signature_ends[i-1], signature_ends[i]) (from zero for the
     * first): what its records follow from, every position relative to the page. Two pages with
     * equal signatures, in displays of equal inline measure, framing and resources, have equal
     * records after subtracting their pages' bases (litryn_text_display_pages_equal). An empty
     * signature is a page that matches nothing. */
    const unsigned char *signatures;
    const size_t *signature_ends;
    /* With a previous display: for each page, a previous page whose signature is equal, or
     * SIZE_MAX. The numbers name that display's pages only while it lives. */
    const size_t *matches;
    size_t matched_pages;
    size_t taken_pages; /* Of them, pages taken unsigned by the request's `local`. */
    /* Pending pages left undecided and unsigned (litryn_text_display_defer_page). */
    size_t undecided_pages;
    litryn_u64 plan_generation; /* The request's. */
    /* Each line's signature, bytes [line_signature_ends[i-1], line_signature_ends[i]): what its
     * records follow from apart from its position, so a line moved to another place or page
     * matches. Lines taken, translated, from the previous display on pages that matched none of
     * its pages, and lines built whose records equal taking one: matched_lines. */
    const unsigned char *line_signatures;
    const size_t *line_signature_ends;
    size_t matched_lines;
    /* With matched lines: for each line, the previous display's line it was taken from (on a page
     * that matched none), or whose records it was built with exactly as taking that line would
     * give them (a line of a paragraph composed again, whose signature names its new plan), or
     * SIZE_MAX. NULL when none was. */
    const size_t *line_matches;
    /* Of the matched lines, those carried: moved lines referenced as ranges of the previous
     * display's chunks without their records being built (PUBLISHING "Proportionate updates"). */
    size_t carried_lines;
    /* Of the records this capture packed into chunks, those kept whole because a value would not
     * fit (litryn_text_display_packed_cluster, _draw): none for ordinary text. */
    size_t wide_records;
    /* Lines of pages geometry left pending (litryn_glyph_geometry_view.built_pages): neither built
     * nor taken from an earlier display. */
    size_t unbuilt_lines;
    /* Per exact line, the least numbers of its records as this display numbers them, kept where
     * its page's records were packed (a page shared whole keeps none): a later display carrying
     * the line moves them by the carry's differences rather than reading its records. NULL: none.
     */
    const litryn_text_display_line_least *line_least;
    /* Pages [0, exact_pages), their lines [0, exact_lines), clusters [0, exact_clusters) and
     * draws [0, exact_draws) have records, but those of a page `pending` marks (NULL: none); a
     * later or marked page is pending: placed (its page, line and line boxes are exact) but
     * holding no records or rules (litryn_text_display_page_exact). A whole display's are its
     * counts. */
    size_t exact_pages, exact_lines, exact_clusters, exact_draws;
    const bool *pending;
    /* With exact sources (litryn_text_display_request): one past the furthest page holding a line
     * at one of them, 0 when none is in this text or when they were not looked for (every page
     * exact, no later text reading them); exact_pages is at least this. */
    size_t sources_exact;
} litryn_text_display_view;

/* Whether page p of a display is exact (litryn_text_display_view.exact_pages). */
static inline bool litryn_text_display_page_exact(const litryn_text_display_view *d, size_t p)
{
    return p < d->exact_pages && (!d->pending || !d->pending[p]);
}

/* Whether line l of a display is exact: on an exact page. */
static inline bool litryn_text_display_line_exact(const litryn_text_display_view *d, size_t l)
{
    return l < d->exact_lines && (!d->pending || !d->pending[d->lines[l].page]);
}

/* One allocation: this header, then its pieces, styles, glyph uses, spacing records, wide records,
 * faces and scales, then its packed clusters and draws. Immutable once built. */
struct litryn_text_display_chunk
{
    litryn_allocator allocator;
    size_t references, bytes;
    /* Its clusters' lines, and its draws', never decrease (litryn_text_display_lines_ascending). */
    bool ascending, unlisted;
    /* Each face and glyph its draws use, once, in the order of first use: face << 32 | glyph; none
     * (unlisted) when a draw's face value names a variable face's instance, which that packing
     * cannot hold (font_resources.h), and readers walk its draws instead. */
    const litryn_u64 *uses;
    size_t use_count;
    size_t flat_draw_count; /* Draws of a flat chunk, zero for a chunk of pieces. */
    /* A chunk of pieces: its records are ranges of other flat chunks, each held once per piece
     * that names it, and its own records for lines built afresh. */
    const litryn_text_display_piece *pieces;
    size_t piece_count;
    /* What its packed records name (litryn_text_display_packed_cluster, _draw): face values, and
     * horizontal scales as numerator and denominator. */
    const litryn_text_display_spacing *spacing;
    const litryn_text_display_cluster *wide_clusters;
    const litryn_text_draw *wide_draws;
    const litryn_u64 *faces, *scales;
};

/* A packed cluster and draw of chunk c as their records. */
static inline litryn_text_display_cluster
litryn_text_display_unpack_cluster(const litryn_text_display_chunk *c,
                                   const litryn_text_display_packed_cluster *x)
{
    if (x->flags & LITRYN_TEXT_DISPLAY_PACKED_WIDE)
    {
        return c->wide_clusters[x->extra];
    }
    const litryn_layout_unit start =
        litryn_text_display_wide40(x->inline_start_high, x->inline_start);
    litryn_text_display_cluster y = {
        .geometry = {.inline_start = start,
                     .shape_advance = x->shape_advance,
                     .inline_end = start + x->width,
                     .source_cluster = x->source_cluster,
                     .line = x->line,
                     .visual_ordinal = x->visual_ordinal,
                     .first_glyph = x->first_glyph,
                     .glyph_count = x->glyph_count,
                     .suppressed = (x->flags & LITRYN_TEXT_DISPLAY_PACKED_SUPPRESSED) != 0,
                     .display_empty = (x->flags & LITRYN_TEXT_DISPLAY_PACKED_EMPTY) != 0},
        .logical_start = x->logical_start,
        .text_start = x->text_start,
        .logical_length = x->logical_length,
        .first_mapping = x->first_mapping,
        .mapping_count = x->mapping_count,
        .text_length = x->text_length,
        .level = x->level,
        .direction = (litryn_typesetting_direction)x->direction};
    if (x->flags & LITRYN_TEXT_DISPLAY_PACKED_SPACING)
    {
        const litryn_text_display_spacing *s = &c->spacing[x->extra];
        y.geometry.word_space_delta = s->word_space_delta;
        y.geometry.tracking_delta = s->tracking_delta;
        y.geometry.fixed_tracking = s->fixed_tracking;
        y.geometry.desired_word_space = s->desired_word_space;
        y.geometry.desired_letter_spacing = s->desired_letter_spacing;
        y.geometry.math_glue_delta = s->math_glue_delta;
    }
    return y;
}

static inline litryn_text_draw
litryn_text_display_unpack_draw(const litryn_text_display_chunk *c,
                                const litryn_text_display_packed_draw *x)
{
    if (x->face == LITRYN_TEXT_DISPLAY_WIDE_DRAW)
    {
        return c->wide_draws[x->glyph];
    }
    return (litryn_text_draw){
        .geometry = {.face = {c->faces[x->face]},
                     .inline_origin =
                         litryn_text_display_wide40(x->inline_origin_high, x->inline_origin),
                     .block_origin =
                         litryn_text_display_wide40(x->block_origin_high, x->block_origin),
                     .inline_advance = x->inline_advance,
                     .block_advance = x->block_advance,
                     .horizontal_scale_numerator = c->scales[(size_t)2 * x->scale],
                     .horizontal_scale_denominator = c->scales[(size_t)2 * x->scale + 1u],
                     .source_glyph = x->source_glyph,
                     .source_cluster = x->source_cluster,
                     .line = x->line,
                     .cluster = x->cluster,
                     .glyph = x->glyph},
        .style = x->style};
}

/* The chunk holding a piece's records: its source, or the page's own chunk. */
static inline const litryn_text_display_chunk *
litryn_text_display_piece_chunk(const litryn_text_display_page_records *r,
                                const litryn_text_display_piece *p)
{
    return p->source ? p->source : r->chunk;
}

/* The piece holding cluster k (draws: draw k) of a page whose chunk is pieces: the last one
 * starting at or before it, found by halving (pieces are in record order). */
static inline const litryn_text_display_piece *
litryn_text_display_piece_of(const litryn_text_display_page_records *r, size_t k, bool draws)
{
    size_t lo = 0;
    size_t hi = r->piece_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if ((draws ? r->pieces[mid].first_draw : r->pieces[mid].first_cluster) <= k)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return &r->pieces[lo];
}

/* Cluster k and draw k of a page as its chunk holds them: every number relative to the page's
 * bases, page zero. */
static inline litryn_text_display_cluster
litryn_text_display_raw_cluster(const litryn_text_display_page_records *r, size_t k)
{
    if (!r->piece_count)
    {
        return r->wide_clusters ? r->wide_clusters[k]
                                : litryn_text_display_unpack_cluster(r->chunk, r->clusters + k);
    }
    const litryn_text_display_piece *p = litryn_text_display_piece_of(r, k, false);
    litryn_text_display_cluster c = litryn_text_display_unpack_cluster(
        litryn_text_display_piece_chunk(r, p), p->clusters + (k - p->first_cluster));
    c.geometry.source_cluster += p->source_cluster;
    c.geometry.line += p->line;
    c.geometry.first_glyph += p->glyph;
    c.geometry.inline_start += p->x;
    c.geometry.inline_end += p->x;
    c.first_mapping += p->mapping;
    c.text_start += p->text;
    c.logical_start += p->logical;
    return c;
}

static inline litryn_text_draw
litryn_text_display_raw_draw(const litryn_text_display_page_records *r, size_t k)
{
    if (!r->piece_count)
    {
        return r->wide_draws ? r->wide_draws[k]
                             : litryn_text_display_unpack_draw(r->chunk, r->draws + k);
    }
    const litryn_text_display_piece *p = litryn_text_display_piece_of(r, k, true);
    litryn_text_draw d = litryn_text_display_unpack_draw(litryn_text_display_piece_chunk(r, p),
                                                         p->draws + (k - p->first_draw));
    d.geometry.source_glyph += p->source_glyph;
    d.geometry.source_cluster += p->source_cluster;
    d.geometry.line += p->line;
    d.geometry.cluster += p->cluster;
    d.geometry.inline_origin += p->x;
    d.geometry.block_origin += p->y;
    d.style += p->style;
    return d;
}

/* Cluster k and draw k of a page with every number made global. */
static inline litryn_text_display_cluster
litryn_text_display_page_cluster(const litryn_text_display_page_records *r, size_t k)
{
    litryn_text_display_cluster c = litryn_text_display_raw_cluster(r, k);
    /* Each sum is a number the chunk was built from, so each fits its field again. */
    c.geometry.source_cluster = (litryn_u32)(r->source_cluster + c.geometry.source_cluster);
    c.geometry.page = (litryn_u32)r->page;
    c.geometry.line = (litryn_u32)(r->line + c.geometry.line);
    c.geometry.first_glyph = (litryn_u32)(r->draw_base + c.geometry.first_glyph);
    c.first_mapping = (litryn_u32)(r->mapping + c.first_mapping);
    c.text_start = r->text + c.text_start;
    c.logical_start = r->logical + c.logical_start;
    return c;
}

static inline litryn_text_draw
litryn_text_display_page_draw(const litryn_text_display_page_records *r, size_t k)
{
    litryn_text_draw d = litryn_text_display_raw_draw(r, k);
    d.geometry.source_glyph = (litryn_u32)(r->source_glyph + d.geometry.source_glyph);
    d.geometry.source_cluster = (litryn_u32)(r->source_cluster + d.geometry.source_cluster);
    d.geometry.page = (litryn_u32)r->page;
    d.geometry.line = (litryn_u32)(r->line + d.geometry.line);
    d.geometry.cluster = (litryn_u32)(r->cluster_base + d.geometry.cluster);
    d.style = (litryn_u32)(r->style_base + d.style);
    return d;
}

/* The page holding cluster i, draw i or style i of a display (i below the view's count). */
static inline const litryn_text_display_page_records *
litryn_text_display_page_of(const litryn_text_display_view *d, size_t i, unsigned what)
{
    size_t lo = 0;
    size_t hi = d->page_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_text_display_page_records *r = &d->page_records[mid];
        const size_t first = what == 0   ? r->first_cluster
                             : what == 1 ? r->first_draw
                                         : r->first_style;
        if (first <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    /* Pages without records start where the next does: step back to the one holding i. */
    while (lo)
    {
        const litryn_text_display_page_records *r = &d->page_records[lo];
        const size_t first = what == 0   ? r->first_cluster
                             : what == 1 ? r->first_draw
                                         : r->first_style;
        const size_t count = what == 0   ? r->cluster_count
                             : what == 1 ? r->draw_count
                                         : r->style_count;
        if (i >= first && i - first < count)
        {
            break;
        }
        --lo;
    }
    return &d->page_records[lo];
}

/* The page holding cluster, draw or style i, from *page onward: constant time while i only grows,
 * a search otherwise. *page is updated; start it at zero. */
static inline const litryn_text_display_page_records *
litryn_text_display_seek(const litryn_text_display_view *d, size_t *page, size_t i, unsigned what)
{
    for (size_t p = *page; p < d->page_count && p < *page + 4; ++p)
    {
        const litryn_text_display_page_records *r = &d->page_records[p];
        const size_t first = what == 0   ? r->first_cluster
                             : what == 1 ? r->first_draw
                                         : r->first_style;
        const size_t count = what == 0   ? r->cluster_count
                             : what == 1 ? r->draw_count
                                         : r->style_count;
        if (i >= first && i - first < count)
        {
            *page = p;
            return r;
        }
    }
    const litryn_text_display_page_records *r = litryn_text_display_page_of(d, i, what);
    *page = (size_t)(r - d->page_records);
    return r;
}

/* Cluster i, draw i and style i of a display, global: a search over its pages. */
static inline litryn_text_display_cluster
litryn_text_display_cluster_at(const litryn_text_display_view *d, size_t i)
{
    const litryn_text_display_page_records *r = litryn_text_display_page_of(d, i, 0);
    return litryn_text_display_page_cluster(r, i - r->first_cluster);
}

static inline litryn_text_draw litryn_text_display_draw_at(const litryn_text_display_view *d,
                                                           size_t i)
{
    const litryn_text_display_page_records *r = litryn_text_display_page_of(d, i, 1);
    return litryn_text_display_page_draw(r, i - r->first_draw);
}

static inline litryn_text_draw_style litryn_text_display_style_at(const litryn_text_display_view *d,
                                                                  size_t i)
{
    const litryn_text_display_page_records *r = litryn_text_display_page_of(d, i, 2);
    return r->styles[i - r->first_style];
}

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

/* How cluster c of page records r stands turned (litryn_glyph_turn), from its first glyph's
 * style: false for an upright cluster and one with no glyph. */
static inline bool litryn_text_display_cluster_turn(const litryn_text_display_page_records *r,
                                                    const litryn_text_display_cluster *c,
                                                    litryn_glyph_turn *out)
{
    if (!c->geometry.glyph_count || c->geometry.first_glyph < r->first_draw ||
        c->geometry.first_glyph - r->first_draw >= r->draw_count)
    {
        return false;
    }
    const litryn_text_draw d =
        litryn_text_display_page_draw(r, c->geometry.first_glyph - r->first_draw);
    if (d.style < r->first_style || d.style - r->first_style >= r->style_count)
    {
        return false;
    }
    const litryn_text_draw_style *t = &r->styles[d.style - r->first_style];
    if (!litryn_text_draw_style_turned(t))
    {
        return false;
    }
    *out = (litryn_glyph_turn){{t->axes[0], t->axes[1], t->axes[2], t->axes[3]},
                               {t->place[0], t->place[1]},
                               {t->anchor[0], t->anchor[1]}};
    return true;
}

/* Where the caret stands at the end of a turned line with no text of its own (an empty paragraph's,
 * an empty hard line or a number's or label's): `inline_at` along the line unturned, its last
 * cluster's end or its origin, and how it is turned there, as its last glyph or the line itself.
 * False for a line whose clusters show no glyph. */
static inline bool litryn_text_display_line_end(const litryn_text_display_view *d, size_t line,
                                                litryn_text_line_end *out)
{
    const litryn_glyph_geometry_line *l = &d->lines[line];
    if (l->cluster_count)
    {
        const litryn_text_display_page_records *shown = &d->page_records[l->page];
        size_t i = l->first_cluster + l->cluster_count - shown->first_cluster;
        litryn_text_display_cluster c = litryn_text_display_page_cluster(shown, --i);
        out->inline_at = c.geometry.inline_end;
        while (!litryn_text_display_cluster_turn(shown, &c, &out->turn))
        {
            if (i == l->first_cluster - shown->first_cluster)
            {
                return false;
            }
            c = litryn_text_display_page_cluster(shown, --i);
        }
        return true;
    }
    for (size_t low = 0, high = d->empty_turn_count; low < high;)
    {
        const size_t middle = low + (high - low) / 2;
        if (d->empty_turns[middle].line == line)
        {
            out->inline_at = l->inline_origin;
            out->turn = d->empty_turns[middle].turn;
            return true;
        }
        if (d->empty_turns[middle].line < line)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return false;
}

/* A glyph geometry stop (litryn_glyph_geometry_request.stop, user the display request the
 * geometry is captured for): the pages its capture makes exact, so that geometry builds those and
 * leaves the others pending (`pending`: page_count flags, all clear). */
litryn_result litryn_text_display_stop(void *user, const litryn_glyph_geometry_view *g,
                                       size_t *pages, bool *pending);
/* Complete staging; failure preserves output. Resources retained, all lower
 * geometry/composition records copied. Caller allocator must outlive the result. */
litryn_result litryn_text_display_capture(litryn_allocator, const litryn_text_display_request *,
                                          litryn_text_display **);
void litryn_text_display_destroy(litryn_text_display *);
litryn_result litryn_text_display_get(const litryn_text_display *, litryn_text_display_view *);
/* The stamp of the composition the display was captured from (litryn_line_compose_request.stamp),
 * zero for none: a later layout's composition reaches it (litryn_line_compose_request.reach). */
litryn_u64 litryn_text_display_composition(const litryn_text_display *);

/* Whether page pa of a and page pb of b hold equal records once each page's bases are subtracted:
 * its lines, clusters, glyphs, logical, display and source positions, mappings and the display
 * bytes they cover, draws and their styles, decorations, page and line boxes. The independent check
 * behind the signature; it costs a pass over the two pages' records. */
litryn_result litryn_text_display_pages_equal(const litryn_text_display *a, size_t pa,
                                              const litryn_text_display *b, size_t pb, bool *equal);

/* Whether every exact page of a stopped display (`part`) holds the records of the same page of
 * `whole`, the same text captured whole: its line orders against whole's ranked among the exact
 * lines (PUBLISHING "Pending pages"). The independent check of a stopped capture. */
litryn_result litryn_text_display_prefix_equal(litryn_allocator, const litryn_text_display *part,
                                               const litryn_text_display *whole, bool *equal);

/* Whether two displays hold equal records throughout: the independent check that taking pages
 * from a previous display left what building them would. */
litryn_result litryn_text_display_equal(const litryn_text_display *, const litryn_text_display *,
                                        bool *equal);

/* Optional frame-construction check while the original itemization is alive.
 * A capture alone has no input lifetime requirement after it returns. */
litryn_result litryn_text_display_validate_input(const litryn_text_display *,
                                                 const litryn_text_itemization *);
#endif
