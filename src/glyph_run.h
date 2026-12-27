#ifndef LITRYN_GLYPH_RUN_H
#define LITRYN_GLYPH_RUN_H
#include "layout_unit.h"
#include "record_ids.h"
#include "typesetting.h"
#include <litryn/allocator.h>

/* Glyph geometry's records (glyph_geometry.h): a placed cluster and a positioned glyph, as a
 * geometry view's accessors give them, every number the story's and every position the page's.
 * Cluster, glyph, page and line indexes are 32-bit, a representation width like the composition's
 * (LITRYN_LINE_COMPOSE_NONE): geometry refuses with LITRYN_ERROR_LIMIT past it. */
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

/* A glyph run (PUBLISHING "Run records and page views"): the clusters and glyphs of at most
 * LITRYN_GLYPH_RUN_LINES consecutive lines of one paragraph, immutable once made, reference
 * counted and freed with its last reference, known by its record id. Its records are relative:
 * a cluster's inline start and end and a glyph's inline origin to its line's inline origin, a
 * glyph's block origin to its line's baseline, a cluster's first glyph and a glyph's cluster to
 * its line's first glyph and cluster, source clusters and glyphs to the run's least ones; a
 * record names neither its page nor its line, which its line gives (litryn_glyph_run_place).
 *
 * Records are packed losslessly. A cluster keeps its relative inline start as a 40-bit signed
 * number, its width and shape advance as 32-bit ones, its ordinal and counts in 16 bits; its
 * spacing terms, zero for most clusters, are a spacing record of the run when any is not. A
 * glyph keeps its relative origins as 40-bit numbers, its advances as 32-bit ones, its face and
 * horizontal scale as entries of the run's tables. A record any of whose values would not fit
 * is kept whole, relative, beside the packed ones (wide records): nothing is truncated. A turned
 * line's glyphs keep their turns whole. */
enum
{
    LITRYN_GLYPH_RUN_LINES = LITRYN_RUN_LINES,
    /* Entries a run's face and scale tables hold at most; a glyph naming another is kept whole. */
    LITRYN_GLYPH_RUN_TABLE = 255
};

#define LITRYN_GLYPH_RUN_SUPPRESSED 1u
#define LITRYN_GLYPH_RUN_EMPTY 2u
#define LITRYN_GLYPH_RUN_SPACING 4u /* Its spacing terms are spacing record `extra`. */
#define LITRYN_GLYPH_RUN_WIDE 8u    /* Kept whole: wide cluster `extra`. */

typedef struct litryn_glyph_run_cluster
{
    litryn_u32 inline_start;
    int32_t width, shape_advance;
    litryn_u32 source_cluster, extra;
    uint16_t visual_ordinal, first_glyph, glyph_count;
    signed char inline_start_high;
    unsigned char flags;
} litryn_glyph_run_cluster;

/* A glyph whose face is LITRYN_GLYPH_RUN_TABLE is kept whole: wide glyph `source_glyph`. */
typedef struct litryn_glyph_run_glyph
{
    litryn_u32 inline_origin, block_origin;
    int32_t inline_advance, block_advance;
    litryn_u32 source_glyph, source_cluster, glyph;
    uint16_t cluster;
    unsigned char face, scale;
    signed char inline_origin_high, block_origin_high;
} litryn_glyph_run_glyph;

typedef struct litryn_glyph_run_spacing
{
    litryn_layout_unit word_space_delta, tracking_delta, fixed_tracking, desired_word_space,
        desired_letter_spacing, math_glue_delta;
} litryn_glyph_run_spacing;

/* A line of a run: where its records stand among the run's. */
typedef struct litryn_glyph_run_line
{
    litryn_u32 first_cluster, cluster_count, first_glyph, glyph_count;
} litryn_glyph_run_line;

typedef struct litryn_glyph_run
{
    litryn_allocator allocator;
    size_t references, bytes;
    litryn_u64 id;
    size_t line_count, cluster_count, glyph_count;
    /* Its shape (litryn_glyph_run_shape): runs of equal records have equal shapes. */
    litryn_u64 shape;
    const litryn_glyph_run_line *lines;
    const litryn_glyph_run_cluster *clusters;
    const litryn_glyph_run_glyph *glyphs;
    const litryn_glyph_run_spacing *spacing;
    /* Wide records: relative as the packed ones are, their page and line zero. */
    const litryn_glyph_geometry_cluster *wide_clusters;
    const litryn_glyph_geometry_glyph *wide_glyphs;
    const litryn_u64 *faces;        /* Face values. */
    const litryn_u64 *scales;       /* Numerator and denominator pairs. */
    const litryn_glyph_turn *turns; /* One per glyph when a line is turned, else NULL. */
    size_t spacing_count, wide_clusters_count, wide_glyphs_count, face_count, scale_count;
} litryn_glyph_run;

/* Where a line of a run stands, which its records are relative to: its page and line number, its
 * first cluster and glyph numbers, its inline origin and baseline, and the source cluster and
 * glyph its run's records count from (the same for each of its lines). */
typedef struct litryn_glyph_run_place
{
    size_t page, line, first_cluster, first_glyph;
    litryn_layout_unit inline_origin, baseline;
    size_t source_cluster, source_glyph;
} litryn_glyph_run_place;

/* One line's records as a run is made of them: `place` its line's, every record whole as geometry
 * gives it, glyph_count turns when the run is turned. */
typedef struct litryn_glyph_run_input
{
    litryn_glyph_run_place place;
    const litryn_glyph_geometry_cluster *clusters;
    size_t cluster_count;
    const litryn_glyph_geometry_glyph *glyphs;
    size_t glyph_count;
    const litryn_glyph_turn *turns;
} litryn_glyph_run_input;

/* Room a maker of many runs keeps between them for packing: zero but for its allocator until
 * the first run, given back by litryn_glyph_run_scratch_release. */
typedef struct litryn_glyph_run_scratch
{
    litryn_allocator allocator;
    unsigned char *room;
    size_t bytes;
} litryn_glyph_run_scratch;

void litryn_glyph_run_scratch_release(litryn_glyph_run_scratch *);

/* A run of the records of `count` lines (1 to LITRYN_GLYPH_RUN_LINES), with one reference and the
 * next id of `ids` (zero without). Each record must name its line's page and line, its glyphs'
 * clusters its line's, and no source cluster or glyph before its place's; a relative value past
 * what a record keeps whole (64-bit positions, 32-bit numbers) is refused with
 * LITRYN_ERROR_LIMIT, as is a spent id source. `turned`: each line gives its glyphs' turns. A
 * failure makes nothing and takes no id. */
litryn_result litryn_glyph_run_make(litryn_allocator, litryn_record_ids *ids,
                                    const litryn_glyph_run_input *lines, size_t count, bool turned,
                                    litryn_glyph_run_scratch *, litryn_glyph_run **out);
/* Another reference to a run. */
void litryn_glyph_run_retain(litryn_glyph_run *);
/* What a run of these lines' records looks like at a glance, cheap to find: its lines' counts of
 * clusters and glyphs, and each line's first and last glyph and extent. Runs of equal records
 * have equal shapes; equal shapes are only candidates. */
litryn_u64 litryn_glyph_run_shape(const litryn_glyph_run_input *lines, size_t count);
/* Whether two runs hold the same records, each read relative to its lines' places. */
bool litryn_glyph_run_equal(const litryn_glyph_run *a, const litryn_glyph_run *b);
/* Drops a reference; the last frees the run. NULL is ignored. */
void litryn_glyph_run_release(litryn_glyph_run *);

/* Cluster k of line `line` of the run, whole, its numbers and positions those `at` gives. */
static inline litryn_glyph_geometry_cluster litryn_glyph_run_cluster_at(const litryn_glyph_run *r,
                                                                        size_t line, size_t k,
                                                                        litryn_glyph_run_place at)
{
    const litryn_glyph_run_cluster *p = &r->clusters[r->lines[line].first_cluster + k];
    litryn_glyph_geometry_cluster c;
    if (p->flags & LITRYN_GLYPH_RUN_WIDE)
    {
        c = r->wide_clusters[p->extra];
        c.inline_start += at.inline_origin;
        c.inline_end += at.inline_origin;
    }
    else
    {
        const litryn_layout_unit start =
            (litryn_layout_unit)p->inline_start_high * INT64_C(4294967296) +
            (litryn_layout_unit)p->inline_start;
        c = (litryn_glyph_geometry_cluster){
            .inline_start = start + at.inline_origin,
            .inline_end = start + p->width + at.inline_origin,
            .shape_advance = p->shape_advance,
            .source_cluster = p->source_cluster,
            .visual_ordinal = p->visual_ordinal,
            .first_glyph = p->first_glyph,
            .glyph_count = p->glyph_count,
            .suppressed = (p->flags & LITRYN_GLYPH_RUN_SUPPRESSED) != 0,
            .display_empty = (p->flags & LITRYN_GLYPH_RUN_EMPTY) != 0};
        if (p->flags & LITRYN_GLYPH_RUN_SPACING)
        {
            const litryn_glyph_run_spacing *s = &r->spacing[p->extra];
            c.word_space_delta = s->word_space_delta;
            c.tracking_delta = s->tracking_delta;
            c.fixed_tracking = s->fixed_tracking;
            c.desired_word_space = s->desired_word_space;
            c.desired_letter_spacing = s->desired_letter_spacing;
            c.math_glue_delta = s->math_glue_delta;
        }
    }
    c.source_cluster = (litryn_u32)(c.source_cluster + at.source_cluster);
    c.first_glyph = (litryn_u32)(c.first_glyph + at.first_glyph);
    c.page = (litryn_u32)at.page;
    c.line = (litryn_u32)at.line;
    return c;
}

/* Glyph k of line `line` of the run, whole, as litryn_glyph_run_cluster_at gives a cluster. */
static inline litryn_glyph_geometry_glyph litryn_glyph_run_glyph_at(const litryn_glyph_run *r,
                                                                    size_t line, size_t k,
                                                                    litryn_glyph_run_place at)
{
    const litryn_glyph_run_glyph *p = &r->glyphs[r->lines[line].first_glyph + k];
    litryn_glyph_geometry_glyph g;
    if (p->face == LITRYN_GLYPH_RUN_TABLE)
    {
        g = r->wide_glyphs[p->source_glyph];
    }
    else
    {
        g = (litryn_glyph_geometry_glyph){
            .face = {r->faces[p->face]},
            .inline_origin = (litryn_layout_unit)p->inline_origin_high * INT64_C(4294967296) +
                             (litryn_layout_unit)p->inline_origin,
            .block_origin = (litryn_layout_unit)p->block_origin_high * INT64_C(4294967296) +
                            (litryn_layout_unit)p->block_origin,
            .inline_advance = p->inline_advance,
            .block_advance = p->block_advance,
            .horizontal_scale_numerator = r->scales[2u * (size_t)p->scale],
            .horizontal_scale_denominator = r->scales[2u * (size_t)p->scale + 1],
            .source_glyph = p->source_glyph,
            .source_cluster = p->source_cluster,
            .cluster = p->cluster,
            .glyph = p->glyph};
    }
    g.inline_origin += at.inline_origin;
    g.block_origin += at.baseline;
    g.source_glyph = (litryn_u32)(g.source_glyph + at.source_glyph);
    g.source_cluster = (litryn_u32)(g.source_cluster + at.source_cluster);
    g.cluster = (litryn_u32)(g.cluster + at.first_cluster);
    g.page = (litryn_u32)at.page;
    g.line = (litryn_u32)at.line;
    return g;
}

/* Glyph k's turn of line `line` of the run: zero for an upright one. */
static inline litryn_glyph_turn litryn_glyph_run_turn_at(const litryn_glyph_run *r, size_t line,
                                                         size_t k)
{
    return r->turns ? r->turns[r->lines[line].first_glyph + k] : (litryn_glyph_turn){0};
}
#endif
