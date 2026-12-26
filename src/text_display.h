#ifndef LITRYN_TEXT_DISPLAY_H
#define LITRYN_TEXT_DISPLAY_H
#include "edit_map.h"
#include "font_resources.h"
#include "glyph_geometry.h"
#include "gradient.h"
#include "ink.h"
#include "page_box.h"
#include "page_line_boxes.h"
#include "record_ids.h"
#include "stage_work.h"
#include "stop_table.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>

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
           a->inline_end == b->inline_start && litryn_ink_equal(&a->ink, &b->ink);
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

/* What an edit left of the last display's text, borrowed: composition set every paragraph outside
 * `stretches` as it was and started it where it did, and in a frame flow each line outside `lines`
 * (litryn_publishing_flow_view.line_changes; none otherwise) stands in the column and place it
 * stood in. */
typedef struct litryn_text_display_local
{
    litryn_paragraph_stretches stretches;
    litryn_edit_index lines;
    /* Zero permits deferred signing but supplies no placement proof. */
    litryn_u64 plan_generation;
} litryn_text_display_local;

/* An input paragraph's recorded plan and first composition line. Zero
 * identity gives no proof. A paragraph without lines has first_line SIZE_MAX. */
typedef struct litryn_text_display_plan
{
    litryn_u64 identity;
    size_t first_line;
} litryn_text_display_plan;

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
    litryn_text_display_plan (*plan_at)(void *user, size_t paragraph);
    void *plan_user;
    size_t paragraph_identity_count;
    /* Optional, borrowed for the call: the same story's last display, whose pages this one's are
     * matched to by signature. */
    const litryn_text_display *previous;
    /* Optional: the signer glyph geometry called for this display's pages. Capture takes its
     * signatures and matches, and fills each page geometry reused (glyph_geometry_view.reused)
     * from the previous display's matched page. */
    struct litryn_text_display_signer *signer;
    /* Allocates page chunks and signature blocks for reuse in later displays: a matched page whose
     * records equal the previous display's page references its chunk. It must outlive every display
     * that may reference them. Zero: the capture's allocator, and no chunk is shared. */
    litryn_allocator records;
    /* Optional additional allocator known to outlive this display. The composition and source
     * index may be held when made with it, independently of the page chunks. */
    litryn_allocator source_records;
    /* Check every matched page's records against the composition even when the composition's
     * patch proves them (litryn_line_compose_patch); a difference refuses the capture. */
    bool verify;
    /* The plan store's generation plus one (litryn_paragraph_reuse_generation) whose lines this
     * display's are, zero for none: the view keeps it for the next display's `local`. */
    litryn_u64 plan_generation;
    /* Optional, with `previous`: what stands of the plan generation's text. A page of lines that
     * do, those of each flow (LITRYN_PAGE_FLOWS) between the same two stretches, so that their
     * numbers moved alike, can take the signatures of the previous page at its index with as many
     * lines and the same box. With verify the signer signs it independently and refuses a
     * difference. */
    const struct litryn_text_display_local *local;
    /* Optional: the pages captured, zero for every page. Not zero, they are a set (PUBLISHING
     * "Pending pages"): the window [exact_from, exact_pages), each exact source's page, with the
     * page after it where the source stands on its page's last line, and each page taken whole from
     * an exact page of the previous display. Every other page is pending: its lines are placed but
     * hold no records, and no later display takes anything from it. */
    size_t exact_pages;
    size_t exact_from;
    /* With exact_pages: pages [0, exact_prefix) are exact too, as a completion's batch asks. */
    size_t exact_prefix;
    /* With exact_pages: pages [asked_from, asked_end) are exact too, the pages a request asks for
     * before it shows them (EDITOR_APP "Protocol"), wherever they stand. */
    size_t asked_from, asked_end;
    /* With exact_pages: the `shared_count` pages at `shared` are exact too, those another text
     * stands on and needs exact for its own sources (litryn_text_display_view.sourced). */
    const size_t *shared;
    size_t shared_count;
    /* Optional: the exact pages are given, not decided, as a capture made again stops where another
     * display stopped (litryn_text_display_stopped): pages [0, exact_pages), zero for none, but
     * those `exact_pending` marks (page_count flags, or NULL). */
    bool exact_given;
    const bool *exact_pending;
    /* Optional, with exact_pages: byte offsets of the caller's own Source (authored entry 0), the
     * edit's end and the caret's ends, each of whose pages is exact too: the page of each line
     * holding its logical position (an offset in markup takes the text before it). An offset
     * outside this text's own origins adds none. */
    const size_t *exact_sources;
    size_t exact_source_count;
    /* With exact_sources: other texts stand on this one's pages and are asked for those its sources
     * need, which the display names (litryn_text_display_view.sourced). */
    bool sources_shared;
    /* Optional, borrowed: the session's record ids, which each line chunk built takes its id from
     * (litryn_text_display_line_chunk). NULL: built chunks' ids are zero. */
    litryn_record_ids *ids;
} litryn_text_display_request;

/* Signs each page as glyph geometry places it (pass litryn_text_display_sign_page as the geometry
 * request's reuse, with the signer as its user) and names a previous page with an equal
 * signature, whose clusters and glyphs the display then takes instead of geometry building them.
 * The request is everything but geometry and signer, borrowed until capture.
 * The flow is the frame flow, NULL for uniform pages. */
typedef struct litryn_text_display_signer litryn_text_display_signer;
litryn_result litryn_text_display_signer_create(litryn_allocator,
                                                const litryn_text_display_request *,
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
/* The geometry request's take, with the same signer: a page whose lines all stand by the request's
 * `local`, with the counts and box of the plan generation's page at its index, exact there, is that
 * page: its lines are taken from there, its records named as reuse would name them, and its
 * signatures held in page order (litryn_text_display_took_page). With `verify` its lines and the
 * page it would take are named, for geometry to compare with those it places and for the stop, and
 * it is signed as any page. Asked ahead of the pages signed. */
litryn_result litryn_text_display_take_page(void *user, size_t page,
                                            const litryn_glyph_geometry_page *,
                                            const litryn_glyph_placed_range *ranges, size_t count,
                                            size_t *previous_page,
                                            const litryn_glyph_geometry_line **previous);
/* Whether the geometry may leave a page past its stop undecided (litryn_text_display_defer_page):
 * the request's `local` holds, so the edit is its stretches' and every page it left in step is one
 * take_page takes. Without it only signing says which pages an edit left as they stood (any
 * decoration, colour or rule may have changed), so every page is decided, signed in order, before
 * the stop. */
bool litryn_text_display_signer_defers(const litryn_text_display_signer *);
/* The geometry request's took: the signatures of the page take named, held in page order. */
litryn_result litryn_text_display_took_page(void *user, size_t page,
                                            const litryn_glyph_geometry_page *,
                                            const litryn_glyph_geometry_line *);
/* The geometry request's defer: a page left pending is not signed, nor any line of it, and matches
 * nothing, until litryn_text_display_sign_deferred, the geometry request's late, signs it as it is
 * built and names a previous page as sign_page does. */
litryn_result litryn_text_display_defer_page(void *user, size_t page,
                                             const litryn_glyph_geometry_page *,
                                             const litryn_glyph_geometry_line *);
litryn_result litryn_text_display_sign_deferred(void *user, size_t page,
                                                const litryn_glyph_geometry_page *,
                                                const litryn_glyph_geometry_line *,
                                                size_t *previous_page,
                                                const litryn_glyph_geometry_line **previous_lines);

/* Records in chunks (PUBLISHING "Display runs"): immutable once built, freed with their last
 * reference. A run chunk holds the clusters, draws and styles of the lines of one glyph run (or of
 * a page taken from another display), its numbers relative to the chunk: a cluster's line,
 * first_glyph and a draw's line and cluster the chunk's own (its lines' records in order), the
 * source cluster and glyph, mapping, text and logical starts less the chunk's least ones, styles
 * the chunk's, positions less its first line's origin; page is zero. A page's chunk is pieces of
 * run chunks: each piece a range of one run chunk's lines, every number moved by its differences
 * to be relative to the page, its positions by its placement (litryn_text_display_piece). The
 * page's entry here holds the bases that make them global (litryn_text_display_page_cluster and
 * _draw). The page's styles are the range of the display's style numbers its draws use, from
 * first_style. */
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

/* A range of a run chunk's lines, all of one of its page's flows (`flow`, LITRYN_PAGE_FLOWS),
 * standing for records [first_cluster, + cluster_count) and [first_draw, + draw_count) of a page:
 * its records, each number moved by these differences (modular) and its positions by x and y, the
 * page's records relative to its bases, that flow's. */
typedef struct litryn_text_display_piece
{
    const litryn_text_display_chunk *source; /* The run chunk whose records these are. */
    const litryn_text_display_packed_cluster *clusters;
    const litryn_text_display_packed_draw *draws;
    size_t first_cluster, cluster_count, first_draw, draw_count;
    litryn_u32 line, source_cluster, source_glyph, glyph, mapping, cluster, style, flow;
    size_t text, logical;
    litryn_layout_unit x, y;
} litryn_text_display_piece;

/* A line of a run chunk: where its records stand among the chunk's, where its origin stood less the
 * chunk's first line's (x along the line, y its baseline), the least source cluster and glyph,
 * mapping, text and logical start of its records less the chunk's, and the chunk's styles its
 * draws use, [first_style, last_style] (both zero without draws). `name`: what these records are
 * known by. Lines of one name have the same ones, each relative to its line, in any display of the
 * session, even after their chunks are freed. It is a number the line took from the request's
 * counter when its chunk was made; of a line like one in the chunk that chunk was made again from,
 * that line's. Zero, for none: without a counter, or in a chunk of no run
 * (litryn_text_display_chunk.run). */
typedef struct litryn_text_display_run_line
{
    litryn_u64 name;
    litryn_u32 first_cluster, cluster_count, first_draw, draw_count;
    litryn_u32 source_cluster, source_glyph, mapping, first_style, last_style;
    size_t text, logical;
    size_t last_logical; /* Greatest logical start of a cluster, relative to the run. */
    litryn_layout_unit x, y;
} litryn_text_display_run_line;

/* What the numbers of a page's records of one flow (LITRYN_PAGE_FLOWS) count from in the
 * composition and its text. */
typedef struct litryn_text_display_record_base
{
    size_t source_cluster, source_glyph, mapping, text, logical;
} litryn_text_display_record_base;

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
    /* Its records as ranges of run chunks, read through these pieces. */
    const litryn_text_display_piece *pieces;
    size_t piece_count;
    size_t cluster_count, draw_count, style_count;
    /* Where the page's records stand in the display: the numbers of its first ones. */
    size_t page, first_cluster, first_draw, first_style;
    /* What its records' numbers are relative to: in a chunk, the first numbers above and, of each
     * flow's records, the smallest of the rest (zero for a flow without one); zero where the
     * records are global already (a merged view, whose records are of the first flow). */
    size_t cluster_base, draw_base, style_base, line;
    litryn_text_display_record_base from[LITRYN_PAGE_FLOWS];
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

/* One page's lines, kept in a line chunk (PUBLISHING "Proportionate updates"): immutable once
 * built, freed with its last reference, and shared by a later display's page whose lines are
 * these (one geometry took from this page, or one whose signature equals this page's). In a chunk
 * a line's input and composition line, paragraph and logical start are relative to those of the
 * first line of its flow (litryn_glyph_geometry_line.flow), its first cluster and first glyph to
 * the first line's, and its page is zero; its place is on its paper (translated there, or a
 * frame's). The page's entry (litryn_text_display_page_lines) holds the bases. */
typedef struct litryn_text_display_line_chunk
{
    litryn_allocator allocator;
    size_t references, bytes, count;
    /* Its record id (record_ids.h), from the request's counter; zero (none, equal to nothing)
     * without one: a page whose lines another display took keeps its chunk's id, so an equal id
     * names the same lines, relative to their page and in the same fonts
     * (litryn_text_display_view.resource_namespace), in any display of the session, even after the
     * chunk is freed. */
    litryn_u64 id;
    /* Its lines' glyph counts are set, as on a built page: a pending page's lines have none, and an
     * exact page shares only a counted chunk. */
    bool counted;
    /* Each line's input and composition line, and its box's order, count the lines of its flow
     * before it. */
    bool in_order;

    /* Of each flow, how many of its lines are of it, and the least and the greatest of their
     * paragraphs, as the lines hold them (litryn_text_display_line_chunk_flows). */
    struct
    {
        size_t count, least, greatest;
    } flows[LITRYN_PAGE_FLOWS];

    const litryn_glyph_geometry_line *lines;
    /* Framed: each line's box, its page the line's flow and its reading order the line's input
     * line, held in `box_chunk`, which the inspection and the editing index hold too (their page
     * lines: that chunk, the orders of the page's flows and frame zero); with lanes, its column's
     * box alike (else NULL). */
    const litryn_line_box *boxes, *columns;
    const litryn_page_line_boxes *box_chunk;
} litryn_text_display_line_chunk;

/* Whether paragraph a lies before paragraph b, each as a chunk's lines hold it: a number counted
 * from the flow's first line's, below zero (modular) for an earlier paragraph. */
static inline bool litryn_text_display_paragraph_before(size_t a, size_t b)
{
    return a - b > SIZE_MAX / 2;
}

/* Sets a chunk's `flows` from its lines, once those are written. */
void litryn_text_display_line_chunk_flows(litryn_text_display_line_chunk *);

/* What the composition numbers of a page's lines of one flow count from in a line chunk: its first
 * line there, that line's paragraph and logical start; and what a line box's order adds, that line
 * again or the difference ranking gave the flow's lines on this page in a stopped display
 * (litryn_text_display_view.ranked_orders). Zero for a flow the page has no line of. */
typedef struct litryn_text_display_line_base
{
    size_t line, paragraph, logical, order;
} litryn_text_display_line_base;

/* A page's lines: its line chunk (NULL for a page of none) and what makes its numbers global,
 * those of its composition by flow (LITRYN_PAGE_FLOWS). A pending page's lines have no glyphs: each
 * its page's first glyph and a glyph count of zero. A pending page whose lines geometry left
 * unplaced has no chunk either: which lines it holds is known, not where they stand
 * (litryn_text_display_page_held); framed and before the last exact page, its lines' boxes, their
 * columns', are its `unheld_boxes` (else NULL), the previous display's while its ranges and columns
 * stand. `range` is its first line's range (`placed`). */
typedef struct litryn_text_display_page_lines
{
    const litryn_text_display_line_chunk *chunk;
    const litryn_page_line_boxes *unheld_boxes;
    size_t first_line, cluster, glyph;
    litryn_text_display_line_base from[LITRYN_PAGE_FLOWS];
    size_t range;
    bool pending;
} litryn_text_display_page_lines;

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
    const litryn_glyph_geometry_page *page_store;
    size_t page_count;
    const litryn_page_box *page_boxes;
    /* Per page: its lines (read them through litryn_text_display_line_at and the functions after
     * it). A merged view's chunks hold its lines with every number global, its bases zero. */
    const litryn_text_display_page_lines *page_lines;
    /* For each LITRYN_TEXT_DISPLAY_LINE_BLOCK lines, the page holding the first of them; NULL in a
     * merged view. */
    const size_t *line_blocks;
    size_t line_count;
    /* The geometry's, in line order: how each turned line holding no cluster stands. */
    const litryn_glyph_line_turn *empty_turns;
    size_t empty_turn_count;
    /* Per page: its clusters, draws and styles (read them through the functions below). */
    const litryn_text_display_page_records *record_store;
    size_t cluster_count;
    size_t draw_count;
    size_t draw_style_count;            /* Consecutive draws of one run share one. */
    const litryn_text_rule *rule_store; /* Ordered by line, then visual position. */
    size_t rule_count;
    /* The gradients draw styles fill with (litryn_text_draw_style.gradient), the request's, their
     * stops held in `stops`, the display's own lists. */
    const litryn_gradient *gradients;
    size_t gradient_count;
    const litryn_stop_table *stops;
    /* The composition the display was captured from, which it holds, or its own copy of that one's
     * text, mappings, lines and paragraphs: its mappings, each on its composition line, and its
     * text are the display's (litryn_text_display_mapping, litryn_text_display_text). A merged
     * view's holds only its text. */
    const litryn_line_compose_view *composition;
    /* The chunks of the text that composition was made from (litryn_text_itemization_chunks), where
     * a source position is found in it (litryn_text_source_position), held by the display
     * with the composition lines when their allocators outlive the display (records or
     * source_records). NULL with a copy. */
    const litryn_text_sequence *chunks;
    size_t mapping_count;
    size_t display_length;
    size_t storage_bytes;
    /* Where the composition's lines stand, as geometry placed them
     * (litryn_glyph_geometry_view.placed, placed_order): the page and line of each. NULL in a
     * merged view, whose lines are their own. */
    const litryn_glyph_placed_range *placed;
    const size_t *placed_order;
    size_t placed_count;
    /* Framed, when some page's lines are not held: the box of each range's column, its page and
     * frame set (else NULL). */
    const litryn_line_box *placed_columns;
    /* In a stopped display whose exact lines' reading orders are not [0, exact lines) (PUBLISHING
     * "Pending pages") and are not their lines' numbers, each such line's rank among them, which is
     * its line box's order; else NULL (litryn_text_display_page_lines.order). */
    const size_t *ranked_orders;
    bool framed, overset;
    /* Some line is set in a lane of its column (litryn_text_display_line_column). */
    bool lanes;
    /* Signatures of each page and its lines, held together. Equal nonempty
     * page signatures under equal inline measure, framing and resources give
     * equal records relative to the page (litryn_text_display_pages_equal). */
    struct litryn_display_signatures *const *signatures;
    /* With a previous display: for each page, a previous page whose signature is equal, or
     * SIZE_MAX. The numbers name that display's pages only while it lives. */
    const size_t *matches;
    size_t matched_pages;
    /* With a previous display, a nonempty page's line positions differ.
     * Diagnostic only. Check total counts separately. */
    bool lines_moved;
    size_t taken_pages; /* Of them, pages taken unsigned by the request's `local`. */
    /* Pending pages left undecided and unsigned (litryn_text_display_defer_page). */
    size_t undecided_pages;
    litryn_u64 plan_generation; /* The request's. */
    /* Lines built on pages that matched no previous page, whose records
     * equal taking the line glyph geometry took their glyph run from. */
    size_t matched_lines;
    /* With matched lines: for each line, the previous display's line whose records it was built
     * with exactly as taking that line would give them, or SIZE_MAX. NULL when none was. */
    const size_t *line_matches;
    /* Of the records this capture packed into chunks, those kept whole because a value would not
     * fit (litryn_text_display_packed_cluster, _draw): none for ordinary text. */
    size_t wide_records;
    /* Lines of pages geometry left pending (litryn_glyph_geometry_view.built_pages): neither built
     * nor taken from an earlier display. */
    size_t unbuilt_lines;
    /* What its capture did with records (stage_work.h): lines built and signed (made), pages'
     * entries and signature blocks held, individual signatures copied (copied), the page directory
     * and line blocks written (walked). */
    litryn_stage_count counted;
    /* Pages [0, exact_pages), their lines [0, exact_lines), clusters [0, exact_clusters) and
     * draws [0, exact_draws) have records, but those of a page `pending` marks (NULL: none); a
     * later or marked page is pending: it holds no records or rules, its lines are numbered and
     * their text known, and they are placed only where something reads their places
     * (litryn_text_display_page_exact, _page_held). A whole display's are its counts. */
    size_t exact_pages, exact_lines, exact_clusters, exact_draws;
    const bool *pending;
    /* With sources_shared (litryn_text_display_request): page_count flags, the pages made exact for
     * its exact sources; NULL when none is in this text. */
    const bool *sourced;
} litryn_text_display_view;

/* Whether page `page`'s records are a chunk proved, when it was built, against the line chunk the
 * page's lines are (each cluster and draw naming the line whose clusters or glyphs hold it), with
 * the same bases and as many records as its lines hold: its records then name their own lines,
 * which a reader need not walk. */
bool litryn_text_display_page_proved(const litryn_text_display_view *, size_t page);

/* Readers outside the display read its pages, page records and rules through these, never through
 * the view's page_store, record_store and rule_store: what the display holds for a page is its own
 * to arrange (tools/validate.py modules checks these readers). */

/* Page p of a display (p below its page count): its first line, cluster and glyph as the display
 * numbers them, their counts, its block extent and flags. */
static inline litryn_glyph_geometry_page
litryn_text_display_page_at(const litryn_text_display_view *d, size_t p)
{
    return d->page_store[p];
}

/* The records of page p of a display (p below its page count), read through
 * litryn_text_display_page_cluster, _page_draw and the page's numbers. */
static inline const litryn_text_display_page_records *
litryn_text_display_records_at(const litryn_text_display_view *d, size_t p)
{
    return &d->record_store[p];
}

/* Rule i of a display (i below its rule count), in line order, then visual order. */
static inline litryn_text_rule litryn_text_display_rule_at(const litryn_text_display_view *d,
                                                           size_t i)
{
    return d->rule_store[i];
}

/* The first of a display's rules that line l or one after it has. */
static inline size_t litryn_text_display_rules_from(const litryn_text_display_view *d, size_t l)
{
    size_t lo = 0;
    size_t hi = d->rule_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_text_display_rule_at(d, mid).line < l)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* Lines a line block holds (litryn_text_display_view.line_blocks). */
#define LITRYN_TEXT_DISPLAY_LINE_BLOCK 32u

/* The composition line of a unique empty paragraph marker at the given source byte,
 * SIZE_MAX when absent. A generated label's stop stands on its last line. */
size_t litryn_text_display_marker_line(const litryn_text_sequence *chunks,
                                       const litryn_line_compose_view *c, size_t at,
                                       size_t *visited);

/* The page holding line li of a display (li below its line count): the last one starting at or
 * before it that holds it, from the page holding its block's first line, else found by halving. */
size_t litryn_text_display_find_page(const litryn_text_display_view *d, size_t li);

/* The page holding line li of a display: its block's first line's page or the next, else found. */
static inline size_t litryn_text_display_line_page(const litryn_text_display_view *d, size_t li)
{
    if (d->line_blocks)
    {
        const litryn_glyph_geometry_page *at =
            &d->page_store[d->line_blocks[li / LITRYN_TEXT_DISPLAY_LINE_BLOCK]];
        if (li - at->first_line < at->line_count)
        {
            return (size_t)(at - d->page_store);
        }
        if (at + 1 < d->page_store + d->page_count && li - at[1].first_line < at[1].line_count)
        {
            return (size_t)(at + 1 - d->page_store);
        }
    }
    return litryn_text_display_find_page(d, li);
}

/* Whether page p's lines are placed, or it has none: every exact page's are, and those of a pending
 * page something reads the places of (litryn_text_layout_request.places). Another page's lines
 * have only what the composition and the page's ranges say (litryn_text_display_unheld_line): their
 * numbers, paragraph, text range and cluster count, with every place, extent and advance zero, and
 * their box is their column's. */
static inline bool litryn_text_display_page_held(const litryn_text_display_view *d, size_t p)
{
    return d->page_lines[p].chunk || !d->page_store[p].line_count;
}

/* The chunk of page p's lines' boxes, their orders less those of their flows' first lines there
 * (litryn_text_display_line_base.order): NULL for a page of none, in an unframed display, and past
 * the last exact page for one whose lines are not placed. */
static inline const litryn_page_line_boxes *
litryn_text_display_page_box_chunk(const litryn_text_display_view *d, size_t p)
{
    const litryn_text_display_page_lines *e = &d->page_lines[p];
    return e->chunk ? e->chunk->box_chunk : e->unheld_boxes;
}

/* The first line at or after li, below `end`, on a page whose lines are placed; `end` for none. A
 * loop reading places steps past the pages without them with it. */
size_t litryn_text_display_next_held(const litryn_text_display_view *d, size_t li, size_t end);

/* The composition line set as line li of page p, a page whose lines are not placed, and in *range
 * (optional) the index of its range. */
size_t litryn_text_display_unheld_composition_line(const litryn_text_display_view *d, size_t p,
                                                   size_t li, size_t *range);
/* The flow line li of such a page is of, the line, and its box (its column's). */
unsigned litryn_text_display_unheld_flow(const litryn_text_display_view *d, size_t p, size_t li);
litryn_glyph_geometry_line litryn_text_display_unheld_line(const litryn_text_display_view *d,
                                                           size_t p, size_t li);
litryn_line_box litryn_text_display_unheld_box(const litryn_text_display_view *d, size_t p,
                                               size_t li);
/* The least and greatest paragraph of such a page's lines. */
void litryn_text_display_unheld_paragraphs(const litryn_text_display_view *d, size_t p,
                                           size_t *first, size_t *last);

/* Line li of page p of a display (the page holding it), every number global. */
static inline litryn_glyph_geometry_line
litryn_text_display_page_line(const litryn_text_display_view *d, size_t p, size_t li)
{
    const litryn_text_display_page_lines *e = &d->page_lines[p];
    if (!e->chunk)
    {
        return litryn_text_display_unheld_line(d, p, li);
    }
    litryn_glyph_geometry_line l = e->chunk->lines[li - e->first_line];
    const litryn_text_display_line_base *from = &e->from[l.flow];
    l.input_line += from->line;
    l.composition_line += from->line;
    l.page = p;
    l.paragraph += from->paragraph;
    l.logical_start += from->logical;
    l.first_cluster += e->cluster;
    l.first_glyph = e->pending ? e->glyph : l.first_glyph + e->glyph;
    l.glyph_count = e->pending ? 0 : l.glyph_count;
    return l;
}

/* The least and greatest paragraph of page p's lines (a page of none: *first above *last). */
static inline void litryn_text_display_page_paragraphs(const litryn_text_display_view *d, size_t p,
                                                       size_t *first, size_t *last)
{
    const litryn_text_display_page_lines *e = &d->page_lines[p];
    const litryn_text_display_line_chunk *k = e->chunk;
    if (!k || !k->count)
    {
        *first = 1;
        *last = 0;
        if (!litryn_text_display_page_held(d, p))
        {
            litryn_text_display_unheld_paragraphs(d, p, first, last);
        }
        return;
    }
    *first = SIZE_MAX;
    *last = 0;
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        if (k->flows[f].count)
        {
            const size_t least = e->from[f].paragraph + k->flows[f].least;
            const size_t greatest = e->from[f].paragraph + k->flows[f].greatest;
            *first = least < *first ? least : *first;
            *last = greatest > *last ? greatest : *last;
        }
    }
}

/* Line li of a display, every number global. */
static inline litryn_glyph_geometry_line
litryn_text_display_line_at(const litryn_text_display_view *d, size_t li)
{
    return litryn_text_display_page_line(d, litryn_text_display_line_page(d, li), li);
}

/* Line li of page p of a display, a page whose lines are placed (_page_held), as it is held: its
 * place, extents, advances, protrusions, cluster count, flow and flags are the line's
 * (litryn_text_display_line_at), its numbers (lines, page, paragraph, logical start, first cluster
 * and glyph, glyph count) relative to its page's. */
static inline const litryn_glyph_geometry_line *
litryn_text_display_page_placed(const litryn_text_display_view *d, size_t p, size_t li)
{
    const litryn_text_display_page_lines *e = &d->page_lines[p];
    return &e->chunk->lines[li - e->first_line];
}

/* Line li of a display as it is held (litryn_text_display_page_placed). */
static inline const litryn_glyph_geometry_line *
litryn_text_display_line_placed(const litryn_text_display_view *d, size_t li)
{
    return litryn_text_display_page_placed(d, litryn_text_display_line_page(d, li), li);
}

/* The paragraph, logical start and composition line of line li of page p of a display. */
static inline size_t litryn_text_display_page_paragraph(const litryn_text_display_view *d, size_t p,
                                                        size_t li)
{
    if (!d->page_lines[p].chunk)
    {
        return litryn_text_display_unheld_line(d, p, li).paragraph;
    }
    const litryn_glyph_geometry_line *l = litryn_text_display_page_placed(d, p, li);
    return l->paragraph + d->page_lines[p].from[l->flow].paragraph;
}

static inline size_t litryn_text_display_page_logical_start(const litryn_text_display_view *d,
                                                            size_t p, size_t li)
{
    if (!d->page_lines[p].chunk)
    {
        return litryn_text_display_unheld_line(d, p, li).logical_start;
    }
    const litryn_glyph_geometry_line *l = litryn_text_display_page_placed(d, p, li);
    return l->logical_start + d->page_lines[p].from[l->flow].logical;
}

static inline size_t litryn_text_display_page_composition_line(const litryn_text_display_view *d,
                                                               size_t p, size_t li)
{
    if (!d->page_lines[p].chunk)
    {
        return litryn_text_display_unheld_composition_line(d, p, li, NULL);
    }
    const litryn_glyph_geometry_line *l = litryn_text_display_page_placed(d, p, li);
    return l->composition_line + d->page_lines[p].from[l->flow].line;
}

/* The flow line li of page p of a display is of (LITRYN_PAGE_FLOWS). */
static inline unsigned litryn_text_display_page_flow(const litryn_text_display_view *d, size_t p,
                                                     size_t li)
{
    return d->page_lines[p].chunk ? litryn_text_display_page_placed(d, p, li)->flow
                                  : litryn_text_display_unheld_flow(d, p, li);
}

/* The page and display line holding composition line k, found by halving over the ranges placed;
 * false when no page sets it (an overset line). *visited (optional) adds the ranges read. */
bool litryn_text_display_composition_page(const litryn_text_display_view *d, size_t k, size_t *page,
                                          size_t *line, size_t *visited);

static inline size_t litryn_text_display_line_paragraph(const litryn_text_display_view *d,
                                                        size_t li)
{
    return litryn_text_display_page_paragraph(d, litryn_text_display_line_page(d, li), li);
}

static inline size_t litryn_text_display_line_logical_start(const litryn_text_display_view *d,
                                                            size_t li)
{
    return litryn_text_display_page_logical_start(d, litryn_text_display_line_page(d, li), li);
}

static inline size_t litryn_text_display_line_composition_line(const litryn_text_display_view *d,
                                                               size_t li)
{
    return litryn_text_display_page_composition_line(d, litryn_text_display_line_page(d, li), li);
}

/* The box of line li of page p of a framed display, or of its column (`column`,
 * litryn_text_display_line_column). */
static inline litryn_line_box litryn_text_display_page_box(const litryn_text_display_view *d,
                                                           size_t p, size_t li, bool column)
{
    const litryn_text_display_page_lines *e = &d->page_lines[p];
    const litryn_text_display_line_chunk *k = e->chunk;
    litryn_line_box b = !k                     ? litryn_text_display_unheld_box(d, p, li)
                        : column && k->columns ? k->columns[li - e->first_line]
                                               : k->boxes[li - e->first_line];
    b.page = p;
    b.order = d->ranked_orders && li < d->exact_lines
                  ? d->ranked_orders[li]
                  : b.order + e->from[litryn_text_display_page_flow(d, p, li)].order;
    return b;
}

/* The box of line li of a framed display: where it stands, its page, reading order and frame. */
static inline litryn_line_box litryn_text_display_line_box(const litryn_text_display_view *d,
                                                           size_t li)
{
    return litryn_text_display_page_box(d, litryn_text_display_line_page(d, li), li, false);
}

/* The box of line li's column: its lane's column where it is set in a lane (lanes), else its line
 * box. */
static inline litryn_line_box litryn_text_display_line_column(const litryn_text_display_view *d,
                                                              size_t li)
{
    return litryn_text_display_page_box(d, litryn_text_display_line_page(d, li), li, true);
}

/* The graph frame line li of a framed display stands in. */
static inline size_t litryn_text_display_line_frame(const litryn_text_display_view *d, size_t li)
{
    return litryn_text_display_line_box(d, li).frame;
}

/* Reads a display's lines, their boxes and its mappings in order, each found from the last one
 * read (its page, its mapping's piece) rather than looked up; equal to the functions above. */
typedef struct litryn_text_display_reader
{
    const litryn_text_display_view *view;
    /* The page read last: its lines [first, first + count) and its entry (NULL before the first).
     */
    const litryn_text_display_page_lines *entry;
    size_t page, first, count;
    const litryn_line_compose_piece *piece; /* The mapping read last's, and its line's range. */
    const litryn_glyph_placed_range *placed;
} litryn_text_display_reader;

static inline litryn_text_display_reader litryn_text_display_read(const litryn_text_display_view *d)
{
    return (litryn_text_display_reader){.view = d};
}

/* Moves a reader to the page holding line li: its last one's next, else found. */
void litryn_text_display_reader_seek(litryn_text_display_reader *r, size_t li);

/* The entry of the page holding line li (the reader's page). */
static inline const litryn_text_display_page_lines *
litryn_text_display_reader_at(litryn_text_display_reader *r, size_t li)
{
    if (li - r->first >= r->count)
    {
        litryn_text_display_reader_seek(r, li);
    }
    return r->entry;
}

/* The page holding line li. */
static inline size_t litryn_text_display_reader_page(litryn_text_display_reader *r, size_t li)
{
    litryn_text_display_reader_at(r, li);
    return r->page;
}

static inline litryn_glyph_geometry_line
litryn_text_display_read_line(litryn_text_display_reader *r, size_t li)
{
    litryn_text_display_reader_at(r, li);
    return litryn_text_display_page_line(r->view, r->page, li);
}

static inline litryn_line_box litryn_text_display_read_box(litryn_text_display_reader *r, size_t li,
                                                           bool column)
{
    litryn_text_display_reader_at(r, li);
    return litryn_text_display_page_box(r->view, r->page, li, column);
}

static inline size_t litryn_text_display_read_frame(litryn_text_display_reader *r, size_t li)
{
    const litryn_text_display_page_lines *e = litryn_text_display_reader_at(r, li);
    return e->chunk ? e->chunk->boxes[li - r->first].frame
                    : litryn_text_display_unheld_box(r->view, r->page, li).frame;
}

/* Line li, on a page whose lines are placed, as it is held (litryn_text_display_page_placed). */
static inline const litryn_glyph_geometry_line *
litryn_text_display_read_placed(litryn_text_display_reader *r, size_t li)
{
    const litryn_text_display_page_lines *e = litryn_text_display_reader_at(r, li);
    return &e->chunk->lines[li - r->first];
}

static inline size_t litryn_text_display_read_paragraph(litryn_text_display_reader *r, size_t li)
{
    litryn_text_display_reader_at(r, li);
    return litryn_text_display_page_paragraph(r->view, r->page, li);
}

static inline size_t litryn_text_display_read_logical_start(litryn_text_display_reader *r,
                                                            size_t li)
{
    litryn_text_display_reader_at(r, li);
    return litryn_text_display_page_logical_start(r->view, r->page, li);
}

static inline size_t litryn_text_display_read_composition_line(litryn_text_display_reader *r,
                                                               size_t li)
{
    litryn_text_display_reader_at(r, li);
    return litryn_text_display_page_composition_line(r->view, r->page, li);
}

/* The display line placed from composition line k, SIZE_MAX for one placed nowhere (overset); k
 * itself in a merged view. */
static inline size_t litryn_text_display_source_line(const litryn_text_display_view *d, size_t k)
{
    if (!d->placed) /* Merged, or no line of it placed. */
    {
        return k < d->line_count ? k : SIZE_MAX;
    }
    const litryn_glyph_placed_range *r =
        litryn_glyph_placed_find(d->placed, d->placed_order, d->placed_count, k, false);
    return r ? r->line + (k - r->composition) : SIZE_MAX;
}

/* That line read in order: its range the last one's while it holds it. */
static inline size_t litryn_text_display_read_source_line(litryn_text_display_reader *r, size_t k)
{
    const litryn_text_display_view *d = r->view;
    if (d->placed && (!r->placed || k - r->placed->composition >= r->placed->count))
    {
        const litryn_glyph_placed_range *at =
            litryn_glyph_placed_find(d->placed, d->placed_order, d->placed_count, k, false);
        if (!at)
        {
            return SIZE_MAX;
        }
        r->placed = at;
    }
    return d->placed ? r->placed->line + (k - r->placed->composition)
                     : litryn_text_display_source_line(d, k);
}

/* Mapping i of a display, its line the display line it stands on. */
static inline litryn_line_compose_mapping
litryn_text_display_mapping(const litryn_text_display_view *d, size_t i)
{
    litryn_line_compose_mapping m = litryn_line_compose_mapping_at(d->composition, i);
    m.line = litryn_text_display_source_line(d, m.line);
    return m;
}

/* Mapping i of a display read in order: its piece the last one's while it holds it. */
static inline litryn_line_compose_mapping
litryn_text_display_read_mapping(litryn_text_display_reader *r, size_t i)
{
    const litryn_line_compose_view *c = r->view->composition;
    if (c->mappings)
    {
        return litryn_text_display_mapping(r->view, i);
    }
    const litryn_line_compose_piece *p = r->piece;
    if (!p || i < p->first[LITRYN_LINE_COMPOSE_MAPPINGS] ||
        i >= p->end[LITRYN_LINE_COMPOSE_MAPPINGS])
    {
        p = r->piece = litryn_line_compose_seek(c, LITRYN_LINE_COMPOSE_MAPPINGS, i);
    }
    litryn_line_compose_mapping m = p->mappings[i - p->delta[LITRYN_LINE_COMPOSE_MAPPINGS]];
    m.line = litryn_text_display_read_source_line(r, m.line + p->delta[LITRYN_LINE_COMPOSE_LINES]);
    m.display_start += p->delta[LITRYN_LINE_COMPOSE_BYTES];
    m.logical_start += p->logical;
    return m;
}

/* The display's text from byte `start` (below its display length), what a cluster's text_start or
 * a mapping's display_start names, and in *length how many bytes stand together there: at least
 * to the end of the line holding it, so a cluster's or a line's text is read in one. */
static inline const unsigned char *litryn_text_display_text(const litryn_text_display_view *d,
                                                            size_t start, size_t *length)
{
    const litryn_line_compose_view *c = d->composition;
    if (c->display_utf8 || !c->piece_count)
    {
        *length = d->display_length - start;
        return litryn_line_compose_text(c, start);
    }
    const litryn_line_compose_piece *p =
        litryn_line_compose_seek(c, LITRYN_LINE_COMPOSE_BYTES, start);
    *length = p->end[LITRYN_LINE_COMPOSE_BYTES] - start;
    return p->bytes + (start - p->delta[LITRYN_LINE_COMPOSE_BYTES]);
}

/* Whether bytes [start, start + length) of a display's text are `bytes`. */
static inline bool litryn_text_display_text_is(const litryn_text_display_view *d, size_t start,
                                               const unsigned char *bytes, size_t length)
{
    if (start > d->display_length || length > d->display_length - start)
    {
        return false;
    }
    while (length)
    {
        size_t n = 0;
        const unsigned char *at = litryn_text_display_text(d, start, &n);
        n = n < length ? n : length;
        if (!n || !at || !bytes || memcmp(at, bytes, n))
        {
            return false;
        }
        start += n;
        bytes += n;
        length -= n;
    }
    return true;
}

/* Whether a capture of q may leave pages pending. */
static inline bool litryn_text_display_stops(const litryn_text_display_request *q)
{
    return q->exact_given || q->exact_pages;
}

/* Whether a display's capture stopped: it leaves pages pending. */
static inline bool litryn_text_display_stopped(const litryn_text_display_view *d)
{
    return d->pending || d->exact_pages < d->page_count;
}

/* Whether page p of a display is exact (litryn_text_display_view.exact_pages). */
static inline bool litryn_text_display_page_exact(const litryn_text_display_view *d, size_t p)
{
    return p < d->exact_pages && (!d->pending || !d->pending[p]);
}

/* Whether line l of a display is exact: on an exact page. */
static inline bool litryn_text_display_line_exact(const litryn_text_display_view *d, size_t l)
{
    return l < d->exact_lines && (!d->pending || !d->pending[litryn_text_display_line_page(d, l)]);
}

/* One allocation: this header, then its pieces, styles and glyph uses, or its lines, styles, glyph
 * uses, style key, spacing records, wide records, faces and scales, then its packed clusters and
 * draws. Immutable once built. */
struct litryn_text_display_chunk
{
    litryn_allocator allocator;
    size_t references, bytes;
    /* Its clusters' lines, and its draws', never decrease (litryn_text_display_lines_ascending). */
    bool ascending, unlisted;
    /* The line chunk its records were proved against when it was built, one reference held, or
     * NULL (litryn_text_display_page_proved). */
    const litryn_text_display_line_chunk *proved;
    /* Each face and glyph its draws use, once, in the order of first use: face << 32 | glyph; none
     * (unlisted) when a draw's face value names a variable face's instance, which that packing
     * cannot hold (font_resources.h), and readers walk its draws instead. A page's chunk lists
     * them when each of its pieces is a listed run chunk's draws whole. */
    const litryn_u64 *uses;
    size_t use_count;
    size_t flat_draw_count; /* Draws of a run chunk, zero for a page's chunk of pieces. */
    /* A page's chunk: its records are ranges of run chunks, each held once per piece naming it. */
    const litryn_text_display_piece *pieces;
    size_t piece_count;
    /* A run chunk: its lines, its packed records and its styles (a page's chunk holds its styles
     * in its page entry). */
    const litryn_text_display_run_line *lines;
    size_t line_count;
    const litryn_text_display_packed_cluster *clusters;
    const litryn_text_display_packed_draw *draws;
    const litryn_text_draw_style *styles;
    size_t style_count;
    /* The glyph run whose lines it holds (its record id), zero for one no later display takes: a
     * turned run's, one with gradient text, a page's taken from another display. Its least source
     * cluster and glyph less the run's (litryn_glyph_run_use). */
    litryn_u64 run;
    litryn_u32 run_source_cluster, run_source_glyph;
    /* What its styles follow from besides the run: the colours and text-strokes over its bytes
     * (from the byte before them when they do not start the text, `after`), clipped to them and
     * relative to their start, `key_length` bytes. */
    const litryn_text_display_color *colors;
    const litryn_text_display_line *strokes;
    size_t color_count, stroke_count, key_length;
    bool after;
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

/* The piece holding cluster k (draws: draw k, below the page's count) of a page whose chunk is
 * pieces: the last one starting at or before it (pieces are in record order), looked for first
 * where k's share of the page's records puts it, as a page's pieces are lines of like length. */
static inline const litryn_text_display_piece *
litryn_text_display_piece_of(const litryn_text_display_page_records *r, size_t k, bool draws)
{
    const size_t total = draws ? r->draw_count : r->cluster_count;
    size_t i = k < total ? (size_t)((litryn_u64)k * r->piece_count / total) : r->piece_count - 1;
    while (i && (draws ? r->pieces[i].first_draw : r->pieces[i].first_cluster) > k)
    {
        --i;
    }
    while (i + 1 < r->piece_count &&
           (draws ? r->pieces[i + 1].first_draw : r->pieces[i + 1].first_cluster) <= k)
    {
        ++i;
    }
    return &r->pieces[i];
}

/* The run chunk's line that holds cluster k (draws: draw k) of a page, of the page's line `line`
 * (its number in the display, as the page's); NULL where they are no run chunk's. */
static inline const litryn_text_display_run_line *
litryn_text_display_run_line_of(const litryn_text_display_page_records *r, size_t k, bool draws,
                                size_t line)
{
    if (!r->piece_count || k >= (draws ? r->draw_count : r->cluster_count) || line < r->line)
    {
        return NULL;
    }
    const litryn_text_display_piece *p = litryn_text_display_piece_of(r, k, draws);
    const size_t at = (litryn_u32)((litryn_u32)(line - r->line) - p->line);
    return p->source && p->source->run && at < p->source->line_count ? &p->source->lines[at] : NULL;
}

/* Cluster k and draw k of a page, held by its piece p (litryn_text_display_piece_of), as the
 * page's chunk holds them: every number relative to the page's bases, page zero. */
static inline litryn_text_display_cluster
litryn_text_display_piece_cluster(const litryn_text_display_page_records *r,
                                  const litryn_text_display_piece *p, size_t k)
{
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
litryn_text_display_piece_draw(const litryn_text_display_page_records *r,
                               const litryn_text_display_piece *p, size_t k)
{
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

/* Cluster k and draw k of a page as its chunk holds them: every number relative to the page's
 * bases, page zero; and the flow they are of (optional). */
static inline litryn_text_display_cluster
litryn_text_display_raw_cluster(const litryn_text_display_page_records *r, size_t k, unsigned *flow)
{
    if (!r->piece_count)
    {
        if (flow)
        {
            *flow = LITRYN_PAGE_FLOW_TEXT;
        }
        return r->wide_clusters ? r->wide_clusters[k]
                                : litryn_text_display_unpack_cluster(r->chunk, r->clusters + k);
    }
    const litryn_text_display_piece *p = litryn_text_display_piece_of(r, k, false);
    if (flow)
    {
        *flow = p->flow;
    }
    return litryn_text_display_piece_cluster(r, p, k);
}

static inline litryn_text_draw
litryn_text_display_raw_draw(const litryn_text_display_page_records *r, size_t k, unsigned *flow)
{
    if (!r->piece_count)
    {
        if (flow)
        {
            *flow = LITRYN_PAGE_FLOW_TEXT;
        }
        return r->wide_draws ? r->wide_draws[k]
                             : litryn_text_display_unpack_draw(r->chunk, r->draws + k);
    }
    const litryn_text_display_piece *p = litryn_text_display_piece_of(r, k, true);
    if (flow)
    {
        *flow = p->flow;
    }
    return litryn_text_display_piece_draw(r, p, k);
}

/* Cluster k and draw k of a page with every number made global. */
static inline litryn_text_display_cluster
litryn_text_display_page_cluster(const litryn_text_display_page_records *r, size_t k)
{
    unsigned flow;
    litryn_text_display_cluster c = litryn_text_display_raw_cluster(r, k, &flow);
    const litryn_text_display_record_base *from = &r->from[flow];
    /* Each sum is a number the chunk was built from, so each fits its field again. */
    c.geometry.source_cluster = (litryn_u32)(from->source_cluster + c.geometry.source_cluster);
    c.geometry.page = (litryn_u32)r->page;
    c.geometry.line = (litryn_u32)(r->line + c.geometry.line);
    c.geometry.first_glyph = (litryn_u32)(r->draw_base + c.geometry.first_glyph);
    c.first_mapping = (litryn_u32)(from->mapping + c.first_mapping);
    c.text_start = from->text + c.text_start;
    c.logical_start = from->logical + c.logical_start;
    return c;
}

static inline litryn_text_draw
litryn_text_display_page_draw(const litryn_text_display_page_records *r, size_t k)
{
    unsigned flow;
    litryn_text_draw d = litryn_text_display_raw_draw(r, k, &flow);
    const litryn_text_display_record_base *from = &r->from[flow];
    d.geometry.source_glyph = (litryn_u32)(from->source_glyph + d.geometry.source_glyph);
    d.geometry.source_cluster = (litryn_u32)(from->source_cluster + d.geometry.source_cluster);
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
        const litryn_text_display_page_records *r = &d->record_store[mid];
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
        const litryn_text_display_page_records *r = &d->record_store[lo];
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
    return &d->record_store[lo];
}

/* The page holding cluster, draw or style i, from *page onward: constant time while i only grows,
 * a search otherwise. *page is updated; start it at zero. */
static inline const litryn_text_display_page_records *
litryn_text_display_seek(const litryn_text_display_view *d, size_t *page, size_t i, unsigned what)
{
    for (size_t p = *page; p < d->page_count && p < *page + 4; ++p)
    {
        const litryn_text_display_page_records *r = &d->record_store[p];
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
    *page = (size_t)(r - d->record_store);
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
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(d, line);
    if (l.cluster_count)
    {
        const litryn_text_display_page_records *shown = &d->record_store[l.page];
        size_t i = l.first_cluster + l.cluster_count - shown->first_cluster;
        litryn_text_display_cluster c = litryn_text_display_page_cluster(shown, --i);
        out->inline_at = c.geometry.inline_end;
        while (!litryn_text_display_cluster_turn(shown, &c, &out->turn))
        {
            if (i == l.first_cluster - shown->first_cluster)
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
            out->inline_at = l.inline_origin;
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
/* Shared or verified placement and complete line signatures, relative
 * to each page. The caller checks the bases and publication identity. */
bool litryn_text_display_same_page_lines(const litryn_text_display_view *, size_t previous,
                                         const litryn_text_display_view *, size_t page);

/* Equal nonempty signatures prove equal line inputs apart from placement. */
bool litryn_text_display_same_signature(const litryn_text_display_view *, size_t,
                                        const litryn_text_display_view *, size_t);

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
