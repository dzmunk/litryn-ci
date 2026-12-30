#ifndef LITRYN_LINE_GEOMETRY_H
#define LITRYN_LINE_GEOMETRY_H
#include "chunk_driver.h"
#include "margin_protrusion.h"
#include "record_ids.h"
#include "stage_work.h"

/* Private typographic baseline boxes. Signed Q31.32 inches, positive downward;
 * each Paragraph starts at zero. No ink bounds or glyph positioning. */
typedef struct litryn_line_geometry_font_metrics_request
{
    const litryn_typesetting_result *typesetting;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction;
    litryn_u32 units_per_em;
} litryn_line_geometry_font_metrics_request;

typedef struct litryn_line_geometry_font_metrics
{
    int64_t ascent, descent; /* Nonnegative design-unit magnitudes. */
} litryn_line_geometry_font_metrics;

typedef litryn_result (*litryn_line_geometry_font_metrics_fn)(
    void *, const litryn_line_geometry_font_metrics_request *, litryn_line_geometry_font_metrics *);

typedef struct litryn_line_geometry_strut_request
{
    const litryn_typesetting_result *typesetting;
    size_t paragraph, logical_start, logical_length;
    unsigned char base_level;
} litryn_line_geometry_strut_request;

typedef struct litryn_line_geometry_strut
{
    litryn_layout_unit above_baseline, below_baseline; /* Nonnegative, positive sum. */
    /* The extents of the face typed text takes, where no text is yet: the line's content. */
    litryn_layout_unit ascent, descent;
    /* A leading in em (LANGUAGE §6), nothing negative in it; an em of zero for none. Each line's
     * leading is then that of its largest text (litryn_line_geometry_leading), and the strut above
     * is that of a line without text. */
    litryn_quantity_length leading;
} litryn_line_geometry_strut;

/* Whether text of key `key` gives its line a leading: every text but a prose script's and a note's
 * mark's, whose size follows the text they stand in. An inline object and a drop cap give none
 * either, whose runs say so. */
static inline bool litryn_line_geometry_leads(const litryn_typesetting_key *key)
{
    return key->position == LITRYN_TYPOGRAPHY_POSITION_NORMAL;
}

/* The leading of a line whose largest text has key `key`, by `leading` (litryn_layout_leading);
 * both zero for text so small that it gives none. Letters set as small capitals the face lacks
 * have their text's own, not their smaller size's. */
litryn_result litryn_line_geometry_leading(litryn_quantity_length leading,
                                           const litryn_typesetting_key *key,
                                           litryn_layout_unit *above, litryn_layout_unit *below);

typedef litryn_result (*litryn_line_geometry_strut_fn)(void *,
                                                       const litryn_line_geometry_strut_request *,
                                                       litryn_line_geometry_strut *);

typedef struct litryn_line_geometry_result litryn_line_geometry_result;

typedef struct litryn_line_geometry_request
{
    const litryn_margin_protrusion_result *protrusion;
    litryn_line_geometry_font_metrics_fn font_metrics;
    void *font_metrics_user;
    litryn_line_geometry_strut_fn strut;
    void *strut_user;
    /* Optional: the result built on the protrusion that `protrusion` took its lines from
     * (litryn_margin_protrusion_request.previous). Its paragraphs whose every line the
     * composition's patch kept, in place before the change or moved after it, whose protrusion
     * carried them and whose strut is the one they were built with are taken by reference, its
     * sequence's unchanged runs shared (chunk_driver.h): a line's records follow from its runs,
     * its protrusion, its paragraph's strut and its fonts' metrics alone. Only its records are
     * read, so its borrowed chain may be gone. Any other previous is ignored. */
    const litryn_line_geometry_result *previous;
    /* Optional with previous, when struts_stated: the only input paragraphs whose strut may
     * differ from the one previous's paragraph was made with, numbered as now, as
     * strut_range_count ascending, disjoint [first, end) pairs. A paragraph taken outside them
     * keeps its records' strut unasked. Not struts_stated: every paragraph taken has its strut
     * asked and compared. */
    bool struts_stated;
    const size_t *strut_ranges;
    size_t strut_range_count;
    /* Optional, borrowed for the call: the session's record ids, which each paragraph made anew
     * takes (litryn_driver_build_init_records). NULL: every id is zero. */
    litryn_record_ids *ids;
    /* The oracle, with previous: every paragraph taken is made again and compared with the one
     * taken (litryn_driver_stage.verify); a difference refuses the build. */
    bool verify;
} litryn_line_geometry_request;

typedef struct litryn_line_geometry_paragraph
{
    size_t input_paragraph, first_line, line_count;
    litryn_layout_unit block_extent;
} litryn_line_geometry_paragraph;

typedef struct litryn_line_geometry_line
{
    size_t input_line, paragraph;
    litryn_layout_unit logical_inline_advance, optical_inline_advance;
    litryn_layout_unit left_protrusion, right_protrusion;
    litryn_layout_unit strut_above, strut_below, content_ascent, content_descent;
    litryn_layout_unit above_baseline, below_baseline, block_start, baseline, block_end;
    size_t first_fragment, fragment_count;
} litryn_line_geometry_line;

/* A measurement fragment's extents. Its face, key, script and direction are its runs' in the
 * composition (litryn_line_compose_run, by measurement_fragment), which it does not repeat. */
typedef struct litryn_line_geometry_fragment
{
    size_t line, measurement_fragment;
    int64_t design_ascent, design_descent;
    litryn_layout_unit ascent, descent;
    bool object; /* An inline object's extents, not a face's (design extents zero). */
} litryn_line_geometry_fragment;

typedef struct litryn_line_geometry_work
{
    /* metric_calls asked the callback; metrics_reused took the answer of the run before, of the
     * same identity: together a fragment each. */
    size_t paragraphs, lines, strut_calls, metric_calls, metrics_reused;
    size_t measurement_fragments, final_runs_examined, empty_lines, display_only_lines;
    size_t strut_dominant_lines, content_ascent_dominant, content_descent_dominant;
    size_t peak_fragments_per_line;
    /* Taken from `previous` with their paragraphs (counted in none of the above but strut_calls),
     * and their fragments. */
    size_t carried_lines, carried_fragments;
    /* The walk's work (litryn_driver_report_count), and the struts of taken paragraphs compared
     * with the ones their records were made with. */
    litryn_stage_count counted;
} litryn_line_geometry_work;

typedef enum litryn_line_geometry_outcome
{
    LITRYN_LINE_GEOMETRY_READY = 0,
    LITRYN_LINE_GEOMETRY_INVALID_METRICS,
    LITRYN_LINE_GEOMETRY_INVALID_STRUT
} litryn_line_geometry_outcome;

typedef struct litryn_line_geometry_report
{
    litryn_line_geometry_outcome outcome;
    litryn_line_geometry_result *result;
    size_t paragraph, line, measurement_fragment; /* SIZE_MAX when not applicable. */
    litryn_line_geometry_work work;
} litryn_line_geometry_report;

/* Records kept by reference between results (PUBLISHING "Proportionate updates"): a build's
 * paragraphs, lines, fragments and struts, numbered as that build numbered them, held by every
 * paragraph chunk of a result made from one of them, freed with the last. */
typedef struct litryn_line_geometry_chunk litryn_line_geometry_chunk;

/* One paragraph's records, as the build that made them numbered them, and what to add to each
 * number to make it the view's: derived when read from the paragraph's place in the result's
 * sequence (its bases, sums of the counts before it) and from the composition, never stored.
 * A reader derives input_delta only for its paragraph reads and measurement_delta only for its
 * fragment reads, the deltas those reads add. */
typedef struct litryn_line_geometry_segment
{
    const litryn_line_geometry_chunk *chunk;
    const litryn_line_geometry_paragraph *paragraph;
    const litryn_line_geometry_strut *strut;
    const litryn_line_geometry_line *lines;
    const litryn_line_geometry_fragment *fragments;
    size_t line_count, fragment_count;
    /* The view's numbers of the paragraph and of its first line and fragment. */
    size_t index, first_line, first_fragment;
    size_t line_delta, paragraph_delta, input_delta, fragment_delta, measurement_delta;
} litryn_line_geometry_segment;

typedef struct litryn_line_geometry_view
{
    const litryn_margin_protrusion_result *protrusion;
    size_t paragraph_count, line_count, fragment_count;
    /* The result viewed, whose records the reader below reads. */
    const litryn_line_geometry_result *result;
    /* The records as one array each when one build made them all as numbered here (a result
     * that keeps no paragraph of another), else NULL: for callers that want arrays, such as tests
     * of a fresh build. */
    const litryn_line_geometry_paragraph *paragraphs;
    const litryn_line_geometry_strut *struts;
    const litryn_line_geometry_line *lines;
    const litryn_line_geometry_fragment *fragments;
} litryn_line_geometry_view;

/* Reads a view's paragraphs, lines and fragments by number: in constant time while reading
 * within a paragraph or moving on to the next few, else logarithmic in the paragraphs. It keeps
 * the paragraph of the last read of each kind and a cursor at the last paragraph it moved to.
 * Zero-initialize, then set view; keep one per pass rather than copying it. */
typedef struct litryn_line_geometry_reader
{
    const litryn_line_geometry_view *view;
    /* Of the last read of lines, fragments and paragraphs; empty before the first. */
    litryn_line_geometry_segment line, fragment, paragraph;
    litryn_driver_cursor cursor;
    litryn_driver_chunk at; /* The cursor's paragraph; its record NULL for none. */
} litryn_line_geometry_reader;

/* The paragraph holding line (kind 0), fragment (kind 1) or paragraph (kind 2) i, in range. */
const litryn_line_geometry_segment *litryn_line_geometry_seek(litryn_line_geometry_reader *r,
                                                              unsigned kind, size_t i);

/* Paragraph i (in range), numbered as the view numbers it. */
static inline litryn_line_geometry_paragraph
litryn_line_geometry_read_paragraph(litryn_line_geometry_reader *r, size_t i)
{
    if (r->view->paragraphs)
    {
        return r->view->paragraphs[i];
    }
    const litryn_line_geometry_segment *g = litryn_line_geometry_seek(r, 2, i);
    litryn_line_geometry_paragraph p = *g->paragraph;
    p.input_paragraph += g->input_delta;
    p.first_line += g->line_delta;
    return p;
}

/* Paragraph i's strut (in range), as its records were made with. */
static inline litryn_line_geometry_strut
litryn_line_geometry_read_strut(litryn_line_geometry_reader *r, size_t i)
{
    return r->view->struts ? r->view->struts[i] : *litryn_line_geometry_seek(r, 2, i)->strut;
}

static inline litryn_line_geometry_line litryn_line_geometry_line_at(litryn_line_geometry_reader *r,
                                                                     size_t i)
{
    if (r->view->lines)
    {
        return r->view->lines[i];
    }
    const litryn_line_geometry_segment *g = litryn_line_geometry_seek(r, 0, i);
    litryn_line_geometry_line l = g->lines[i - g->first_line];
    l.input_line += g->line_delta;
    l.paragraph += g->paragraph_delta;
    l.first_fragment += g->fragment_delta;
    return l;
}

static inline litryn_line_geometry_fragment
litryn_line_geometry_fragment_at(litryn_line_geometry_reader *r, size_t i)
{
    if (r->view->fragments)
    {
        return r->view->fragments[i];
    }
    const litryn_line_geometry_segment *g = litryn_line_geometry_seek(r, 1, i);
    litryn_line_geometry_fragment f = g->fragments[i - g->first_fragment];
    f.line += g->line_delta;
    f.measurement_fragment += g->measurement_delta;
    return f;
}

/* Both callbacks are required, synchronous, deterministic and non-reentrant.
 * Result holds its paragraphs' chunks and borrows the immutable lower chain.
 * No backend token is retained. Operational errors preserve the entire report;
 * semantic invalid metrics/strut publish a NULL result. Destroy before protrusion.
 * Font metrics apply even to zero-glyph or display-only fragments. Horizontal
 * expansion, glyph y offsets/advances and visual order never change line height. */
litryn_result litryn_line_geometry_build(litryn_allocator, const litryn_line_geometry_request *,
                                         litryn_line_geometry_report *);
void litryn_line_geometry_destroy(litryn_line_geometry_result *);
litryn_result litryn_line_geometry_get(const litryn_line_geometry_result *,
                                       litryn_line_geometry_view *);
/* The result r's paragraphs were walked from (its request's previous), NULL when it made every
 * one, and the identities of that result's paragraphs the walk named, made again: every other
 * paragraph of *from is one of r's, taken. Valid while r is. A later stage built on *from walks
 * with them (block_layout.h). */
litryn_result litryn_line_geometry_walk(const litryn_line_geometry_result *r,
                                        const litryn_line_geometry_result **from,
                                        litryn_driver_change *named);
/* The identity of paragraph `paragraph`'s chunk (litryn_driver_chunk.identity): kept by a
 * paragraph taken into a later result; zero out of range. */
litryn_u64 litryn_line_geometry_identity(const litryn_line_geometry_result *r, size_t paragraph);
/* The paragraph whose chunk has that identity, in time logarithmic in the paragraphs; SIZE_MAX
 * with none. */
size_t litryn_line_geometry_named(const litryn_line_geometry_result *r, litryn_u64 identity);
/* Whether two results hold equal records: the check of one that carried records. */
bool litryn_line_geometry_equal(const litryn_line_geometry_result *,
                                const litryn_line_geometry_result *);

/* Allocation-free vertical measurement of one actually composed candidate.
 * Uses the same fragment metrics, exact scaling and strut maxima as final
 * geometry. No shaping or horizontal refinement is performed here. The view,
 * callback environment and pre-resolved paragraph strut are borrowed for this
 * synchronous call only. Operational failures preserve output; invalid metrics
 * or strut return the same semantic outcome as the ordinary geometry builder.
 * Returned line starts at zero, has no horizontal facts, and owns no fragments. */
typedef struct litryn_line_geometry_measure_request
{
    const litryn_line_compose_view *composition;
    size_t line;
    litryn_line_geometry_strut strut;
    litryn_line_geometry_font_metrics_fn font_metrics;
    void *font_metrics_user;
} litryn_line_geometry_measure_request;

typedef struct litryn_line_geometry_measurement
{
    litryn_line_geometry_outcome outcome;
    litryn_line_geometry_line line;
    litryn_line_geometry_work work;
    size_t invalid_fragment; /* SIZE_MAX unless invalid font metrics. */
} litryn_line_geometry_measurement;

litryn_result litryn_line_geometry_measure(const litryn_line_geometry_measure_request *,
                                           litryn_line_geometry_measurement *);
#endif
