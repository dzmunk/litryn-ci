#ifndef LITRYN_LINE_GEOMETRY_H
#define LITRYN_LINE_GEOMETRY_H
#include "margin_protrusion.h"

/* Private typographic baseline boxes: how far a line stands above and below its baseline, in signed
 * Q31.32 inches, neither negative. It follows from the line's runs, its fonts' metrics and its
 * paragraph's strut alone, so nothing is kept of it: a line is measured where it is read. Where a
 * line stands is the frame flow's (pagination_flow), or the stack's of a text in no frame
 * (litryn_pagination_build). No ink bounds or glyph positioning. */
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

/* The space a paragraph asks before and after its lines, neither negative. Nothing collapses or is
 * trimmed: between two paragraphs stand the one's after and the other's before. */
typedef struct litryn_line_geometry_space
{
    litryn_layout_unit before, after;
} litryn_line_geometry_space;

typedef struct litryn_line_geometry_space_request
{
    size_t paragraph, line_count; /* The input paragraph, and its lines. */
} litryn_line_geometry_space_request;

typedef litryn_result (*litryn_line_geometry_space_fn)(void *,
                                                       const litryn_line_geometry_space_request *,
                                                       litryn_line_geometry_space *);

typedef struct litryn_line_geometry_work
{
    /* lines were measured. metric_calls asked the callback; metrics_reused took the answer of the
     * run before, of the same identity: together a measurement fragment each. */
    size_t lines, strut_calls, space_calls, metric_calls, metrics_reused, final_runs_examined;
} litryn_line_geometry_work;

/* By what a text's lines are measured. The callbacks, of which `space` alone may be missing, are
 * synchronous, deterministic and non-reentrant. */
typedef struct litryn_line_geometry_request
{
    const litryn_margin_protrusion_result *protrusion; /* Of the lines' composition. */
    litryn_line_geometry_font_metrics_fn font_metrics;
    void *font_metrics_user;
    litryn_line_geometry_strut_fn strut;
    void *strut_user;
    litryn_line_geometry_space_fn space; /* Optional: no space without it. */
    void *space_user;
    litryn_line_geometry_work *work; /* Optional: what every read did, added up. */
} litryn_line_geometry_request;

/* A request at an address of its own, for what reads the lines later. Where its callbacks' users
 * and its count are gone by then, others that answer alike are set first. */
typedef struct litryn_line_geometry
{
    litryn_allocator allocator;
    litryn_line_geometry_request by;
} litryn_line_geometry;

litryn_result litryn_line_geometry_create(litryn_allocator, const litryn_line_geometry_request *,
                                          litryn_line_geometry **out);
void litryn_line_geometry_destroy(litryn_line_geometry *);

typedef struct litryn_line_geometry_line
{
    /* Its leading, that of its largest text or its paragraph's strut, and its content's extents. */
    litryn_layout_unit strut_above, strut_below, content_ascent, content_descent;
    litryn_layout_unit above_baseline, below_baseline; /* The larger of the two: its box. */
    /* Its text's extents alone, no inline object's: a line's on a path. The face's that typed text
     * takes where it has none. */
    litryn_layout_unit text_ascent, text_descent;
} litryn_line_geometry_line;

typedef enum litryn_line_geometry_outcome
{
    LITRYN_LINE_GEOMETRY_READY = 0,
    LITRYN_LINE_GEOMETRY_INVALID_METRICS, /* Negative. */
    LITRYN_LINE_GEOMETRY_INVALID_STRUT,   /* Negative, or nothing in all. */
    LITRYN_LINE_GEOMETRY_INVALID_SPACE    /* Negative. */
} litryn_line_geometry_outcome;

/* Measures a composition's lines one after another, keeping the last line's box, the last
 * paragraph's strut and the last font's metrics, which the next read most often asks again. */
typedef struct litryn_line_geometry_reader
{
    const litryn_line_geometry *geometry;
    litryn_line_compose_view composed;
    litryn_typesetting_view typesetting;
    litryn_line_geometry_line line;
    litryn_line_geometry_strut strut;
    size_t line_held, strut_held; /* Whose they are, and one more: zero for none. */
    const litryn_line_compose_run *asked;
    litryn_line_geometry_font_metrics answer;
    litryn_quantity_length led, led_size; /* The last leading taken of a text's size. */
    litryn_layout_unit lead[2];
    bool led_capitals;
    litryn_line_geometry_outcome outcome; /* Why a read was refused. */
} litryn_line_geometry_reader;

/* A reader of the lines of the geometry's composition, valid while they and the callbacks are. */
litryn_result litryn_line_geometry_read(const litryn_line_geometry *,
                                        litryn_line_geometry_reader *);
/* Line i's box, i below the composition's line count. What the callbacks give that no line can
 * have is INVALID_ARGUMENT, the reader's outcome saying what. */
litryn_result litryn_line_geometry_line_at(litryn_line_geometry_reader *, size_t i,
                                           litryn_line_geometry_line *out);
/* The space before and after paragraph i of the composition, refused as a line is. */
litryn_result litryn_line_geometry_space_at(litryn_line_geometry_reader *, size_t i,
                                            litryn_line_geometry_space *out);

/* One composed candidate's box, as a reader measures it, its paragraph's strut given. Nothing is
 * allocated; an operational failure preserves the output. */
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
} litryn_line_geometry_measurement;

litryn_result litryn_line_geometry_measure(const litryn_line_geometry_measure_request *,
                                           litryn_line_geometry_measurement *);
#endif
