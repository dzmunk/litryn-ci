#ifndef LITRYN_INSPECTION_CAPTURE_H
#define LITRYN_INSPECTION_CAPTURE_H
#include "native_gap.h"
#include "native_inspection.h"
#include "render_frame.h"

/* Piece k of n's part [*piece_left, *piece_right) of a cluster's box [left, right), split evenly,
 * the first piece leftmost unless rtl: a grapheme across texts shaped as one cluster
 * (litryn_forward_text_pieces) gives each text a part of its box, its inspection region and its
 * editing cell. False where the box is too narrow for every part to have a width. */
static inline bool litryn_text_piece_box(litryn_i64 left, litryn_i64 right, size_t k, size_t n,
                                         bool rtl, litryn_i64 *piece_left, litryn_i64 *piece_right)
{
    if (left >= right || (left < 0 && right > INT64_MAX + left) || !n || k >= n || n > UINT32_MAX ||
        (litryn_u64)(right - left) < n)
    {
        return false;
    }
    const litryn_u64 width = (litryn_u64)(right - left);
    const size_t from = rtl ? n - 1 - k : k;
    /* width / n * i + width % n * i / n, exact and without overflow for i <= n < 2^32. */
    const litryn_u64 q = width / n;
    const litryn_u64 m = width % n;
    *piece_left = left + (litryn_i64)(q * from + m * from / n);
    *piece_right = left + (litryn_i64)(q * (from + 1) + m * (from + 1) / n);
    return true;
}

/* Provider-produced page-local bounds for each draw, in the same dense order.
 * Empty is a proved empty outline, not a provider failure. Provider work happens
 * before capture, never while inspecting an immutable result. */
typedef struct litryn_inspection_outline
{
    litryn_i64 left, top, right, bottom;
    bool empty;
} litryn_inspection_outline;

/* A page's first numbers of each kind its semantic signature relates the others to
 * (litryn_page_semantics). */
typedef struct litryn_page_semantic_base
{
    size_t logical, component, target, authority, source;
} litryn_page_semantic_base;

/* A line the display took from the story's last display (line_matches) on a page that matched
 * none, proved to read the same items as that line, moved (litryn_line_moves_create): its regions
 * and cells are that line's, each number moved by these differences. from SIZE_MAX: not proved,
 * the line is built. */
typedef struct litryn_line_move
{
    size_t from;           /* The last display's line. */
    size_t lo, hi, was_lo; /* The items its extent reads, proved; that line's first. */
    size_t component, target, authority, source; /* Differences (modular), when have. */
    litryn_i64 inline_by, block_by;
    unsigned char have; /* Bits: component 1, target 2, authority 4, source 8. */
} litryn_line_move;

/* Pages whose display records and semantic signatures equal a page of the last capture of the
 * same story: their regions and cells are taken from there, every number rebased by the
 * difference of the two pages' bases. */
typedef struct litryn_inspection_reuse
{
    const size_t *pages; /* Per page: the last capture's equal page, or SIZE_MAX. */
    const litryn_text_display *display, *previous_display;
    const litryn_page_semantic_base *bases, *previous_bases;
    const litryn_native_inspection *inspection;           /* The last capture's. */
    const struct litryn_native_edit_capture *interaction; /* Likewise; editing capture only. */
    /* Optional, per line: the proved moved lines, whose regions and cells pass on. */
    const litryn_line_move *lines;
    /* Optional, per line, set by the captures: bit 1 when its regions passed on, bit 2 its cells.
     * A line with both has the moved line's records, each moved alike. */
    unsigned char *passed;
    /* Optional: gains the exact lines whose regions the capture built, neither taken with their
     * page nor passed on (stage_work.h's made). */
    size_t *made_lines;
    size_t *copied_regions; /* Regions rebuilt from held records instead of referenced. */
} litryn_inspection_reuse;

/* Optional capture_visits excludes the detached index constructor; unchanged on failure.
 * `records` allocates the page chunks, which a later capture of the story may share (a matched
 * page references its chunk instead of copying it): it must outlive every inspection that may
 * reference them. A zero allocator allocates them with the first and shares nothing. */
/* A band of a frame column holding paint and no text of the display's (a table's header or footer
 * rows repeated after a break, LANGUAGE §8): from `top` to `bottom` across the column of display
 * line `line`, which it is recorded on. Bands are in line order. */
typedef struct litryn_inspection_band
{
    size_t line;
    litryn_i64 top, bottom;
} litryn_inspection_band;

/* A frame's inspection, with bands (optional): each is a blank region of its line, across its
 * line's column, generated and read-only (EDIT_REPEATED, no edit target), so a point there is no
 * caret and grants no edit. A page holding a band is built, never taken from the last capture.
 * The glyph outlines are one per draw, or with outline_lines (litryn_font_outline_bounds_pages's
 * lines: a litryn_u32 per exact line) only those of the lines it reads, from each line's start. */
litryn_result litryn_inspection_capture_bands(
    litryn_allocator, litryn_allocator records, const litryn_render_frame *,
    const litryn_inspection_outline *, size_t outline_count, const litryn_vector *outline_lines,
    const litryn_forward_targets *, const litryn_native_gap_placements *,
    const litryn_inspection_reuse *, const litryn_inspection_band *, size_t band_count,
    litryn_inspection_limits, litryn_native_inspection **, size_t *capture_visits);

/* Per exact line of reuse->display, whether its regions pass on from the last capture as a moved
 * line's (reuse->lines): the capture then reads none of its glyphs' outlines, which need not be
 * bounded. Every other line is false. */
litryn_result litryn_inspection_passing_lines(const litryn_inspection_reuse *reuse, bool *passes,
                                              size_t line_count);
#endif
