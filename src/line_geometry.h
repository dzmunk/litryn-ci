#ifndef LITRYN_LINE_GEOMETRY_H
#define LITRYN_LINE_GEOMETRY_H
#include "margin_protrusion.h"

/* Private typographic baseline boxes. Signed Q31.32 inches, positive downward;
 * each Paragraph starts at zero. No ink bounds or glyph positioning. */
typedef struct litryn_line_geometry_font_metrics_request
{
    const litryn_linebreak_result *linebreak;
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
    const litryn_linebreak_result *linebreak;
    size_t paragraph, logical_start, logical_length;
    unsigned char base_level;
} litryn_line_geometry_strut_request;

typedef struct litryn_line_geometry_strut
{
    litryn_layout_unit above_baseline, below_baseline; /* Nonnegative, positive sum. */
    /* The extents of the face typed text takes, where no text is yet: the line's content. */
    litryn_layout_unit ascent, descent;
} litryn_line_geometry_strut;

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
     * (litryn_margin_protrusion_request.previous). A paragraph whose every line the composition's
     * patch kept in place, and whose protrusion carried them, takes its records from there when
     * its strut is the one they were built with: a line's records follow from its runs, its
     * protrusion, its paragraph's strut and its fonts' metrics alone. Only its records are read,
     * so its borrowed chain may be gone. Any other previous is ignored. */
    const litryn_line_geometry_result *previous;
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

typedef struct litryn_line_geometry_view
{
    const litryn_margin_protrusion_result *protrusion;
    const litryn_line_geometry_paragraph *paragraphs;
    size_t paragraph_count;
    const litryn_line_geometry_line *lines;
    size_t line_count;
    const litryn_line_geometry_fragment *fragments;
    size_t fragment_count;
} litryn_line_geometry_view;

/* Both callbacks are required, synchronous, deterministic and non-reentrant.
 * Result owns only three dense vectors and borrows the immutable lower chain.
 * No backend token is retained. Operational errors preserve the entire report;
 * semantic invalid metrics/strut publish a NULL result. Destroy before protrusion.
 * Font metrics apply even to zero-glyph or display-only fragments. Horizontal
 * expansion, glyph y offsets/advances and visual order never change line height. */
litryn_result litryn_line_geometry_build(litryn_allocator, const litryn_line_geometry_request *,
                                         litryn_line_geometry_report *);
void litryn_line_geometry_destroy(litryn_line_geometry_result *);
litryn_result litryn_line_geometry_get(const litryn_line_geometry_result *,
                                       litryn_line_geometry_view *);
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
