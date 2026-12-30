#ifndef LITRYN_INSPECTION_CAPTURE_INTERNAL_H
#define LITRYN_INSPECTION_CAPTURE_INTERNAL_H
#include "cluster_parts.h"
#include "inspection_capture.h"
#include "litryn/vector.h"
#include <stdint.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* The intersection of one item and its sole mapping in this capture's snapshot. */
typedef struct contributor_interval
{
    size_t start, end, component, target;
    litryn_inspection_edit_state state;
    bool no_text; /* It maps bytes that are no text. */
} contributor_interval;

typedef struct capture
{
    litryn_allocator allocator;
    litryn_record_store records; /* The chunks' (litryn_inspection_capture_bands). */
    litryn_inspection_limits limits;
    /* The regions and contributors of the page being built; earlier pages are chunks. */
    litryn_vector regions, contributors, scratch;
    /* The flow (LITRYN_PAGE_FLOWS) of the line read, and that of the regions staged, whose chunk
     * holds lines of one alone: the numbers of a page's two move apart. */
    unsigned flow, staged_flow;
    litryn_vector kept;     /* litryn_record_kept: of those regions, the lines copied whole. */
    litryn_vector segments; /* litryn_inspection_segment, in page order. */
    /* Per segment, the last capture's inspection and its segment there for a page passed
     * through, else NULL and SIZE_MAX: the inspection checks such a chunk by its extent. */
    litryn_vector sources, from;
    litryn_vector built; /* The chunks this capture made: one reference each, released at end. */
    size_t region_base, contributor_base; /* Records in the segments so far. */
    size_t storage, visits, copied_regions;
    /* Short placements in order and the chunks held independently of them. */
    litryn_vector small, retained;
    size_t construction; /* This capture's own visit budget: see litryn_inspection_capture_bands. */
    const litryn_forward_targets *targets;
    litryn_native_gaps *gaps;   /* Optional, as the bands are. */
    const litryn_vector *bands; /* litryn_inspection_band, in line order; band_next the next. */
    size_t band_next;
    litryn_cluster_cuts cuts; /* Of clusters several texts hold (piece_regions). */
    contributor_interval contributor;
    size_t edit_target;
    litryn_forward_cursor near; /* Where the last target read is (litryn_forward_target_at), */
    litryn_evaluated_mapping_cursor mapped; /* and the last mapping. */
    size_t item;           /* The last cluster's first item: where the next one's search starts. */
    size_t staged_cluster; /* The largest cluster of the regions staged, SIZE_MAX none. */
    /* What it takes from the last capture (NULL: nothing), with that one's display, inspection
     * and line boxes read once. */
    const litryn_inspection_reuse *reuse;
    litryn_text_display_view was;
    litryn_inspection_view held;
    /* Moved lines' regions waiting to become one segment: regions [run_first, run_end) of the
     * last inspection's segment run_source, its number run_from there, placed by the differences
     * below on page run_page: run_move knows a component's or a target's where a line holds one. */
    litryn_inspection_segment run_source;
    size_t run_from;
    size_t run_first, run_end, run_lines, run_page;
    size_t run_line, run_cluster;
    litryn_text_move run_move;
    litryn_i64 run_x, run_y;
    /* The lines it builds (litryn_inspection_line) and their draws' outlines; line_next the next
     * of them. The line being built has draws [draw_first, draw_end), theirs from draw_outline. */
    const litryn_vector *lines, *outlines;
    size_t line_next, draw_first, draw_end, draw_outline;
    litryn_inspection_edit_state edit_state;
    bool no_text;  /* What was read last holds bytes that are no text. */
    bool too_wide; /* A region index past its 32-bit width: refused when the capture ends. */
    bool pending;
} capture;

/* A region's 32-bit index; at or past UINT32_MAX marks the capture for refusal
 * (LITRYN_ERROR_LIMIT) instead of being truncated into a result. */
static inline litryn_u32 narrow(capture *b, size_t value)
{
    if (value >= UINT32_MAX)
    {
        b->too_wide = true;
        return 0;
    }
    return (litryn_u32)value;
}

static inline litryn_result charge(capture *b)
{
    if (b->visits == b->construction)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++b->visits;
    return LITRYN_OK;
}

litryn_result litryn_capture_append(capture *b, litryn_vector *v, const void *p, size_t n);
litryn_result litryn_capture_stage(capture *b, const litryn_inspection_region *r);
litryn_result litryn_capture_emit_run(capture *b);
litryn_result litryn_capture_flush(capture *b);
litryn_result litryn_capture_compact(capture *b);
litryn_result litryn_capture_pass_segment(capture *b, const litryn_inspection_segment *g,
                                          size_t from, const litryn_glyph_geometry_page *was,
                                          const litryn_glyph_geometry_page *now, size_t components,
                                          size_t targets);
#endif
