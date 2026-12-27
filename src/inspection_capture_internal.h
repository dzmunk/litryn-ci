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

/* Where the last line found its regions (line_passing): the next line of the last display
 * usually starts where they end. */
typedef struct passing_hint
{
    bool valid;
    size_t line, segment, end;
    litryn_inspection_segment g;
} passing_hint;

/* The intersection of one item and its sole mapping in this capture's snapshot. */
typedef struct contributor_interval
{
    size_t start, end, component, target;
    litryn_inspection_edit_state state;
} contributor_interval;

typedef struct capture
{
    litryn_allocator allocator;
    litryn_record_store records; /* The chunks' (litryn_inspection_capture_bands). */
    litryn_inspection_limits limits;
    /* The regions and contributors of the page being built; earlier pages are chunks. */
    litryn_vector regions, contributors, components, scratch;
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
    const litryn_native_gap_placements *gaps;
    const litryn_inspection_band *bands; /* In line order; band_next the next to place. */
    size_t band_count, band_next;
    litryn_cluster_cuts cuts; /* Of clusters several texts hold (piece_regions). */
    contributor_interval contributor;
    size_t edit_target;
    size_t near;           /* The chunk of the target read last (litryn_forward_target_at). */
    size_t item;           /* The last cluster's first item: where the next one's search starts. */
    size_t staged_cluster; /* The largest cluster of the regions staged, SIZE_MAX none. */
    /* Moved lines' regions waiting to become one segment: regions [run_first, run_end) of the
     * last inspection's segment run_source, placed by the differences below on page run_page. */
    litryn_inspection_segment run_source;
    const litryn_native_inspection *run_inspection; /* run_source's inspection, */
    size_t run_from;                                /* and its number there. */
    size_t run_first, run_end, run_lines, run_page;
    unsigned run_flow;
    size_t run_line, run_cluster, run_component, run_target;
    litryn_i64 run_x, run_y;
    passing_hint hint; /* line_passing's, for the next moved line. */
    /* The glyph outlines: by draw, or with outline_lines from each line's start (UINT32_MAX for a
     * line that holds none). */
    const litryn_inspection_outline *outlines;
    size_t outline_count;
    const litryn_u32 *outline_lines;
    litryn_inspection_edit_state edit_state;
    bool share;    /* A matched page references its chunk. */
    bool too_wide; /* A region index past its 32-bit width: refused when the capture ends. */
    bool pending;
    bool lines_held; /* outline_lines given, even with no line. */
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
litryn_result litryn_capture_pass_segment(capture *b, const litryn_inspection_reuse *u,
                                          const litryn_inspection_segment *g, size_t from, size_t p,
                                          const litryn_glyph_geometry_page *was,
                                          const litryn_glyph_geometry_page *now, size_t components,
                                          size_t targets);
#endif
