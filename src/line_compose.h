#ifndef LITRYN_LINE_COMPOSE_H
#define LITRYN_LINE_COMPOSE_H
#include "edit_map.h"
#include "line_discretionary.h"
#include "line_plan.h"
#include "line_reconstruct.h"

typedef enum litryn_line_compose_outcome
{
    LITRYN_LINE_COMPOSE_READY = 0,
    LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED,
    LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY,
    LITRYN_LINE_COMPOSE_UNSAFE_RECONSTRUCTION_REFUSED,
    LITRYN_LINE_COMPOSE_DISCRETIONARY_REFUSED
} litryn_line_compose_outcome;

typedef enum litryn_line_compose_affinity
{
    LITRYN_LINE_COMPOSE_BEFORE = 0,
    LITRYN_LINE_COMPOSE_AFTER
} litryn_line_compose_affinity;

typedef struct litryn_line_compose_result litryn_line_compose_result;

/* The stages whose records of a line stand with it (line_records.h). */
typedef enum litryn_line_stage
{
    LITRYN_LINE_SPACING,    /* justification.h */
    LITRYN_LINE_EXPANSION,  /* font_expansion.h */
    LITRYN_LINE_TRACKING,   /* tracking.h */
    LITRYN_LINE_PROTRUSION, /* margin_protrusion.h */
    LITRYN_LINE_STAGES
} litryn_line_stage;
typedef struct litryn_line_records litryn_line_records;

/* Lines taken from an earlier composition: this build's lines [line, line + lines) are its
 * [earlier_line, earlier_line + lines). With a count they are all those of this build's paragraphs
 * [paragraph, paragraph + count), its [earlier, earlier + count). Without one they are some of
 * paragraph `paragraph`'s, whose others are composed, and were in its paragraph `earlier`. */
typedef struct litryn_line_compose_take
{
    size_t paragraph, earlier, count;
    size_t line, earlier_line, lines;
    /* The caller holds their very plans, so their plan lines are passed over unread, except under
     * `verify`. */
    bool held;
} litryn_line_compose_take;

/* Taking lines from an earlier composition of the same story by a plan
 * (litryn_line_compose_build_plan): the lines of paragraphs whose plans are the earlier
 * composition's paragraphs' (equal plan identities), and in other paragraphs the lines their plans
 * keep (litryn_line_origin), every other line composed. A taken line's records are that line's, by
 * reference (litryn_line_compose_piece), read with every index moved and its logical and display
 * offsets shifted. What stands right of a break is the same whatever line ends there, so a line
 * composed after a taken one is composed as after that line's own. The earlier composition is read
 * only through its records: it may outlive the inputs it borrowed. */
typedef struct litryn_line_compose_reuse
{
    /* Built with this build's allocator. Never changed; the result holds what it takes of it. */
    const litryn_line_compose_result *previous;
    /* Ascending and apart, each within both compositions' lines. */
    const litryn_line_compose_take *takes;
    size_t take_count;
    /* Each taken line's plan line checked against the earlier line, as an oracle; else only the
     * paragraphs of a take's first and last. */
    bool verify;
} litryn_line_compose_reuse;

typedef struct litryn_line_compose_request
{
    const litryn_typesetting_result *typesetting;
    litryn_layout_unit max_inline_advance;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
    litryn_line_discretionary_policy_fn policy;
    void *policy_user;
    const litryn_line_compose_reuse *reuse; /* Optional; plans only. */
    /* Optional, nonzero: names this result for consumers of the one it patches
     * (litryn_line_compose_patch). Unique in the caller's session. */
    litryn_u64 stamp;
    /* Optional, with stamp: an earlier result's stamp, from which this one keeps a patch composed
     * across every build between (litryn_line_compose_patch_from). */
    litryn_u64 reach;
    /* Optional, borrowed for the build: an engine made of `linebreak` at `max_inline_advance`
     * (litryn_flow_serves; the search's evaluator has one), used instead of measuring the story
     * again. Any other is refused. */
    struct litryn_flow_engine *engine;
    /* Optional: each run's desired spacing (LANGUAGE §6, litryn_desired_fn), in every line's
     * width; NULL sets none. */
    litryn_desired_fn desired;
    void *desired_user;
} litryn_line_compose_request;

typedef struct litryn_line_compose_mapping
{
    size_t line, display_start, display_length;
    litryn_line_discretionary_origin origin; /* Shared ORIGINAL/REPLACEMENT/INSERTION values. */
    size_t logical_start, logical_length;
    litryn_line_compose_affinity affinity;
} litryn_line_compose_mapping;

typedef struct litryn_line_compose_run
{
    size_t line, display_start, display_length;
    /* Its strings are ranges of the typography it was shaped with, which a paragraph taken from an
     * earlier composition need not share with the text's (litryn_typesetting_key_alike). */
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    unsigned char level; /* Final per-line level. */
    litryn_typesetting_direction direction;
    litryn_typesetting_direction shaping_direction; /* Preserved across final L1 subdivision. */
    litryn_typesetting_script script;
    litryn_u32 units_per_em, capabilities;
    size_t first_glyph, glyph_count, first_cluster, cluster_count;
    /* Final bidi may subdivide one selected shaping fragment. Its rounding group
     * stays intact: sum glyph advances across this group's runs, then scale once. */
    size_t measurement_fragment;
    /* A tab (LANGUAGE §4) is a run of its own, one cluster shaped as a space: its advance is
     * the distance to its line's next stop, in layout units, never its glyph's. */
    bool tab;
    /* Whether text set after the line's own, which then goes on, would still change that distance:
     * its stop sets the text after it to its end, its middle or its first full stop, and that text
     * has not taken all of the distance yet. */
    bool tab_open;
    litryn_layout_unit tab_advance;
    int64_t tab_space;         /* Its space's advance in design units: four make a default stop. */
    litryn_tab_held tab_stops; /* Its list the typesetting's it is composed from: read then. */
    /* Its stop's leader, when the gap holds a whole repetition: from glyph leader_first of its
     * one cluster (after its space), leader_glyphs glyphs per repetition, repeated, each advancing
     * nothing, its x_offset where it stands in its repetition in design units. The first
     * repetition starts leader_start from the gap's left and each next one leader_width after it,
     * on a grid of that width from the line's content start (its right in a right-to-left line),
     * so leaders on successive lines line up.
     * leader_glyphs is zero otherwise. */
    litryn_layout_unit leader_start, leader_width;
    litryn_u32 leader_first, leader_glyphs;
    /* An inline object (LANGUAGE §5) is a run of its own, one cluster holding a space's glyph
     * that advances nothing: its advance is its width, kept at a line's end, and object_ascent
     * its height above the baseline, layout units, exact lengths rounded once. */
    bool object;
    litryn_layout_unit object_advance, object_ascent;
    /* Maths' depth below the baseline (LANGUAGE §12), zero for any other object. */
    litryn_layout_unit object_descent;
    /* Whether it is the space between two pieces of inline maths
     * (litryn_typesetting_run.math_gap), discarded at a soft line end. */
    bool math_gap;
    /* A drop cap's letters (LANGUAGE §4): the lines it drops, zero otherwise. Its fonts never
     * set its line's extent; geometry sets it on the baseline that many lines down. */
    unsigned char drop_cap;
    /* Its desired word and letter spacing (LANGUAGE §6), zero for none. */
    litryn_desired_spacing desired;
    /* Where its clusters and glyphs are. A built composition keeps no copy of a run's records
     * that equal the shaping's it was copied from: they are then in the row `shape`
     * (litryn_typesetting_piece.packed), which the composition holds, from its records
     * shape_cluster and shape_glyph on. Each cluster is litryn_line_compose_shaped_cluster of its
     * shaping cluster, each glyph its shaping glyph with cluster_shift added to its cluster.
     * Otherwise shape is NULL and its records are the composition's own, from own_cluster and
     * own_glyph in its arrays. */
    const litryn_typesetting_packed *shape;
    litryn_u32 shape_cluster, shape_glyph;
    size_t logical_shift, display_shift;
    litryn_u32 glyph_shift, cluster_shift, mapping, mapping_count, bidi, own_cluster, own_glyph;
    litryn_line_compose_affinity affinity;
} litryn_line_compose_run;

/* Whether two runs of one paragraph are set by one face in one way: their glyphs are measured
 * together, and what a face gives for one it gives for the other. */
static inline bool litryn_line_compose_same_face(const litryn_line_compose_run *a,
                                                 const litryn_line_compose_run *b)
{
    return litryn_typesetting_same_key(&a->key, &b->key) && a->face.value == b->face.value &&
           a->script.tag[0] == b->script.tag[0] && a->script.tag[1] == b->script.tag[1] &&
           a->script.tag[2] == b->script.tag[2] && a->script.tag[3] == b->script.tag[3] &&
           a->shaping_direction == b->shaping_direction && a->units_per_em == b->units_per_em &&
           a->capabilities == b->capabilities;
}

/* A story's composed runs, glyphs, mappings and bidi runs are counted in 32 bits: a
 * representation width (4,294,967,295 records, several terabytes of composition), not a budget;
 * composition refuses with LITRYN_ERROR_LIMIT beyond it. Byte offsets stay full width. */
#define LITRYN_LINE_COMPOSE_NONE UINT32_MAX /* bidi_run before final bidi assigns one. */

typedef struct litryn_line_compose_cluster
{
    size_t display_start, logical_start;
    litryn_u32 run, display_length, first_glyph, glyph_count;
    litryn_u32 first_mapping, mapping_count, logical_length, bidi_run;
    litryn_u32 flags;
    litryn_line_compose_affinity affinity; /* Meaningful for insertion-only association. */
} litryn_line_compose_cluster;

/* A cluster of a run reading its records from shaping (litryn_line_compose_run.shape): shaping
 * cluster s numbered as the composition numbers its own, run k holding it. */
static inline litryn_line_compose_cluster
litryn_line_compose_shaped_cluster(const litryn_line_compose_run *r, size_t k,
                                   litryn_typesetting_cluster s)
{
    return (litryn_line_compose_cluster){.display_start = s.logical_start + r->display_shift,
                                         .logical_start = s.logical_start + r->logical_shift,
                                         .run = (litryn_u32)k,
                                         .display_length = s.logical_length,
                                         .first_glyph =
                                             (litryn_u32)(s.first_glyph + r->glyph_shift),
                                         .glyph_count = s.glyph_count,
                                         .first_mapping = r->mapping,
                                         .mapping_count = r->mapping_count,
                                         .logical_length = s.logical_length,
                                         .bidi_run = r->bidi,
                                         .flags = s.flags,
                                         .affinity = r->affinity};
}

/* The shaping cluster of such a run's cluster i, counted from its first. */
static inline litryn_typesetting_cluster
litryn_line_compose_shape_cluster(const litryn_line_compose_run *r, size_t i)
{
    return litryn_stored_cluster((const unsigned char *)r->shape, r->shape->columns,
                                 r->shape_cluster + i);
}

/* Its shaping glyphs from glyph i on, counted from its first. */
static inline litryn_glyph_span litryn_line_compose_shape_glyphs(const litryn_line_compose_run *r,
                                                                 size_t i)
{
    return (litryn_glyph_span){(const unsigned char *)r->shape, r->shape->columns,
                               r->shape_glyph + i};
}

typedef struct litryn_line_compose_line
{
    size_t paragraph, logical_start, logical_length, consumed_boundary;
    litryn_lineflow_end end;
    size_t display_start, display_length;
    /* natural_advance includes desired_advance, the desired word and letter spacing (LANGUAGE
     * §6) of its clusters (litryn_desired_line). */
    litryn_layout_unit natural_advance, max_inline_advance, desired_advance;
    /* How far a tab that ends it where no soft wrap does stands from its stop, or from the
     * measure's end before that, zero for any other line: no part of its extent (LANGUAGE §4),
     * but the caret behind the tab stands there (litryn_inspection_cluster). */
    litryn_layout_unit tab_rest;
    bool overfull;
    size_t first_run, run_count, first_mapping, mapping_count;
    size_t first_bidi_run, bidi_run_count, first_visual_cluster, visual_cluster_count;
    /* Where it came from (litryn_line_plan.origins): its plan line's, zero without one. */
    litryn_line_origin origin;
} litryn_line_compose_line;

typedef struct litryn_line_compose_bidi_run
{
    size_t line, logical_start, logical_length;
    unsigned char level;
    litryn_typesetting_direction direction;
    litryn_typesetting_direction shaping_direction; /* Preserved across final L1 subdivision. */
    bool synthetic; /* No logical UAX #9 line exists for a display-only line. */
    size_t first_visual_cluster, visual_cluster_count;
} litryn_line_compose_bidi_run;

typedef struct litryn_line_compose_visual_cluster
{
    litryn_u32 cluster; /* 32-bit record width, see LITRYN_LINE_COMPOSE_NONE. */
} litryn_line_compose_visual_cluster;

typedef struct litryn_line_compose_work
{
    litryn_lineflow_work flow;
    size_t paragraphs, lines, safe_selections, deferred_handoffs;
    size_t reconstructions, discretionaries, patch_retries, prefix_lines, overfull;
    size_t runs, glyphs, clusters, mappings, display_bytes, visual_clusters;
    size_t peak_active_bytes, peak_active_clusters;
    /* Taken from litryn_line_compose_request.reuse: whole paragraphs, and lines, theirs too, in so
     * many runs of lines that follow each other in both compositions. */
    size_t copied_paragraphs, copied_lines, copied_runs;
} litryn_line_compose_work;

typedef struct litryn_line_compose_report
{
    litryn_line_compose_outcome outcome;
    litryn_line_compose_result *result;
    size_t paragraph, line_start, boundary;
    litryn_lineflow_reshape_reason reason;
    litryn_line_reconstruct_outcome reconstruction;
    litryn_line_discretionary_outcome discretionary;
    litryn_line_compose_work work;
} litryn_line_compose_report;

/* A composition's records are pieces: ranges of records in chunks that results share by
 * reference, each numbered as the build that made it numbered it, and what to add to each number
 * to make it the result's. A patched composition takes the records of lines it keeps this way
 * instead of copying them. */
enum
{
    LITRYN_LINE_COMPOSE_BYTES,
    LITRYN_LINE_COMPOSE_MAPPINGS,
    LITRYN_LINE_COMPOSE_RUNS,
    LITRYN_LINE_COMPOSE_GLYPHS,
    LITRYN_LINE_COMPOSE_CLUSTERS,
    LITRYN_LINE_COMPOSE_VISUAL,
    LITRYN_LINE_COMPOSE_LINES,
    LITRYN_LINE_COMPOSE_BIDI,
    LITRYN_LINE_COMPOSE_PARAGRAPHS,
    LITRYN_LINE_COMPOSE_KINDS
};

typedef struct litryn_line_compose_piece
{
    /* The chunk's arrays from its first record. */
    const unsigned char *bytes;
    const litryn_line_compose_mapping *mappings;
    const litryn_line_compose_run *runs;
    const litryn_typesetting_glyph *glyphs;
    const litryn_line_compose_cluster *clusters;
    const litryn_line_compose_visual_cluster *visual; /* NULL: each shows its number's cluster. */
    const litryn_line_compose_line *lines;
    const litryn_line_compose_bidi_run *bidi_runs;
    const litryn_lineflow_paragraph *paragraphs;
    /* The result's numbers of the piece's first records of each kind, and one past its last: of
     * paragraphs, the input paragraphs whose records it holds. */
    size_t first[LITRYN_LINE_COMPOSE_KINDS], end[LITRYN_LINE_COMPOSE_KINDS];
    /* What a chunk's number adds to become the result's, of each kind (of paragraphs, a record's
     * place among the chunk's), of measurement fragments, of logical offsets and of the input
     * paragraph a line or paragraph record names. Sums wrap to each number's width. */
    size_t delta[LITRYN_LINE_COMPOSE_KINDS];
    size_t fragments, logical, input_paragraphs;
    /* Its first line's origin, each next line's one further on (litryn_line_origin_on), where the
     * result's plan names its lines anew; a zero making where they have their records'. */
    litryn_line_origin origin;
    const litryn_line_compose_result *chunk;
    /* Whether the chunk's clusters and glyphs are read through its runs (some read from shaping,
     * litryn_line_compose_run.shape; `clusters` and `glyphs` are then the others'), and
     * the chunk's run index for each: for every LITRYN_LINE_COMPOSE_BLOCK clusters, then glyphs,
     * the run holding the first of them. */
    bool shared;
    const litryn_u32 *run_index[2];
} litryn_line_compose_piece;

/* Records a run index entry covers (litryn_line_compose_piece.run_index). */
#define LITRYN_LINE_COMPOSE_BLOCK 64u

typedef struct litryn_line_compose_view
{
    const litryn_typesetting_result *typesetting;
    size_t display_length;
    size_t paragraph_count;
    size_t line_count;
    size_t mapping_count, run_count, glyph_count, cluster_count;
    size_t bidi_run_count;
    size_t visual_cluster_count;
    /* The pieces in order: read the records through the litryn_line_compose_*_at accessors, which
     * read the arrays below where they are set. */
    const litryn_line_compose_piece *pieces;
    size_t piece_count;
    /* The result viewed: a piece whose chunk it is holds records its own build made; NULL for a
     * view of arrays alone. */
    const litryn_line_compose_result *result;
    /* The records as one array each when one build made them all as numbered here, else NULL:
     * for callers that want arrays, such as the composer's own evaluations and tests of a fresh
     * build. */
    const unsigned char *display_utf8;
    const litryn_line_compose_mapping *mappings;
    const litryn_line_compose_run *runs;
    const litryn_typesetting_glyph *glyph_array; /* cluster indexes composed clusters. */
    const litryn_line_compose_cluster *cluster_array;
    const litryn_line_compose_visual_cluster *visual_clusters;
    const litryn_lineflow_paragraph *paragraph_array;
    const litryn_line_compose_line *line_array;
    const litryn_line_compose_bidi_run *bidi_array;
} litryn_line_compose_view;

/* The piece holding the view's record i of a kind; i is in range (the caller checks against the
 * view's count). The last piece starting at or before i holds it: an empty piece starts where the
 * next one does. */
static inline const litryn_line_compose_piece *
litryn_line_compose_seek(const litryn_line_compose_view *v, unsigned kind, size_t i)
{
    const litryn_line_compose_piece *p = v->pieces;
    size_t lo = 0;
    size_t hi = v->piece_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (p[mid].first[kind] <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return &p[lo];
}

/* The run of piece p's shared chunk holding its cluster (kind CLUSTERS) or glyph (GLYPHS) j,
 * numbered as the chunk numbers them: the one its index names or one of the few after it, else
 * found by a search past those (only many runs of one cluster each are). */
static inline size_t litryn_line_compose_run_holding(const litryn_line_compose_piece *p,
                                                     unsigned kind, size_t j)
{
    const bool clusters = kind == LITRYN_LINE_COMPOSE_CLUSTERS;
    size_t lo = p->run_index[clusters ? 0 : 1][j / LITRYN_LINE_COMPOSE_BLOCK];
    size_t hi = p->end[LITRYN_LINE_COMPOSE_RUNS] - p->delta[LITRYN_LINE_COMPOSE_RUNS];
    for (unsigned step = 0; step < 4; ++step)
    {
        if (lo + 1 >= hi ||
            (clusters ? p->runs[lo + 1].first_cluster : p->runs[lo + 1].first_glyph) > j)
        {
            return lo;
        }
        ++lo;
    }
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if ((clusters ? p->runs[mid].first_cluster : p->runs[mid].first_glyph) <= j)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* Cluster j of piece p's chunk, numbered as the chunk numbers it. */
static inline litryn_line_compose_cluster
litryn_line_compose_chunk_cluster(const litryn_line_compose_piece *p, size_t j)
{
    if (!p->shared)
    {
        return p->clusters[j];
    }
    const size_t k = litryn_line_compose_run_holding(p, LITRYN_LINE_COMPOSE_CLUSTERS, j);
    const litryn_line_compose_run *r = &p->runs[k];
    if (!r->shape)
    {
        return p->clusters[r->own_cluster + (j - r->first_cluster)];
    }
    return litryn_line_compose_shaped_cluster(
        r, k, litryn_line_compose_shape_cluster(r, j - r->first_cluster));
}

/* Glyphs from glyph j of piece p's chunk to the end of its run, their cluster numbers not yet
 * the chunk's (litryn_line_compose_chunk_glyph), and what to add to them to make them so. The
 * chunk's run is needed only for a piece that shares records with shaping. */
static inline litryn_glyph_span litryn_line_compose_run_glyphs(const litryn_line_compose_piece *p,
                                                               const litryn_line_compose_run *r,
                                                               size_t j, litryn_u32 *shift)
{
    *shift = 0;
    if (!r)
    {
        return litryn_glyph_span_of(p->glyphs + j);
    }
    if (!r->shape)
    {
        return litryn_glyph_span_of(p->glyphs + r->own_glyph + (j - r->first_glyph));
    }
    *shift = r->cluster_shift;
    return litryn_line_compose_shape_glyphs(r, j - r->first_glyph);
}

static inline litryn_glyph_span litryn_line_compose_chunk_glyphs(const litryn_line_compose_piece *p,
                                                                 size_t j, litryn_u32 *shift)
{
    const litryn_line_compose_run *run =
        p->shared ? &p->runs[litryn_line_compose_run_holding(p, LITRYN_LINE_COMPOSE_GLYPHS, j)]
                  : NULL;
    return litryn_line_compose_run_glyphs(p, run, j, shift);
}

static inline litryn_typesetting_glyph
litryn_line_compose_chunk_glyph(const litryn_line_compose_piece *p, size_t j)
{
    litryn_u32 shift;
    const litryn_glyph_span glyphs = litryn_line_compose_chunk_glyphs(p, j, &shift);
    litryn_typesetting_glyph g = litryn_glyph_span_at(&glyphs, 0);
    g.cluster = (litryn_u32)(g.cluster + shift);
    return g;
}

/* Record i of each kind numbered as the view numbers it. */
static inline litryn_line_compose_cluster
litryn_line_compose_cluster_at(const litryn_line_compose_view *v, size_t i)
{
    if (v->cluster_array)
    {
        return v->cluster_array[i];
    }
    const litryn_line_compose_piece *p =
        litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_CLUSTERS, i);
    litryn_line_compose_cluster c =
        litryn_line_compose_chunk_cluster(p, i - p->delta[LITRYN_LINE_COMPOSE_CLUSTERS]);
    c.run = (litryn_u32)(c.run + p->delta[LITRYN_LINE_COMPOSE_RUNS]);
    c.display_start += p->delta[LITRYN_LINE_COMPOSE_BYTES];
    c.logical_start += p->logical;
    c.first_glyph = (litryn_u32)(c.first_glyph + p->delta[LITRYN_LINE_COMPOSE_GLYPHS]);
    c.first_mapping = (litryn_u32)(c.first_mapping + p->delta[LITRYN_LINE_COMPOSE_MAPPINGS]);
    if (c.bidi_run != UINT32_MAX)
    {
        c.bidi_run = (litryn_u32)(c.bidi_run + p->delta[LITRYN_LINE_COMPOSE_BIDI]);
    }
    return c;
}

/* Reads clusters in order: finds the run holding a cluster (or the piece, when its records are
 * the chunk's own) once, and reads the clusters up to its end from it. Equal to
 * litryn_line_compose_cluster_at. */
typedef struct litryn_line_compose_reader
{
    const litryn_line_compose_view *view;
    const litryn_line_compose_piece *piece;
    const litryn_line_compose_run *run; /* NULL while the piece's clusters are its own. */
    size_t start, end, k; /* The clusters the run or piece holds, and the run's chunk number. */
} litryn_line_compose_reader;

static inline litryn_line_compose_reader litryn_line_compose_read(const litryn_line_compose_view *v)
{
    return (litryn_line_compose_reader){.view = v};
}

static inline litryn_line_compose_cluster
litryn_line_compose_read_cluster(litryn_line_compose_reader *r, size_t i)
{
    const litryn_line_compose_view *v = r->view;
    if (v->cluster_array)
    {
        return v->cluster_array[i];
    }
    if (i < r->start || i >= r->end)
    {
        const litryn_line_compose_piece *p =
            litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_CLUSTERS, i);
        r->piece = p;
        r->run = NULL;
        r->start = p->first[LITRYN_LINE_COMPOSE_CLUSTERS];
        r->end = p->end[LITRYN_LINE_COMPOSE_CLUSTERS];
        if (p->shared)
        {
            const size_t d = p->delta[LITRYN_LINE_COMPOSE_CLUSTERS];
            r->k = litryn_line_compose_run_holding(p, LITRYN_LINE_COMPOSE_CLUSTERS, i - d);
            r->run = &p->runs[r->k];
            r->start = d + r->run->first_cluster;
            r->end = r->start + r->run->cluster_count;
        }
    }
    const litryn_line_compose_piece *p = r->piece;
    const size_t j = i - p->delta[LITRYN_LINE_COMPOSE_CLUSTERS];
    litryn_line_compose_cluster c =
        !r->run ? p->clusters[j]
        : !r->run->shape
            ? p->clusters[r->run->own_cluster + (j - r->run->first_cluster)]
            : litryn_line_compose_shaped_cluster(
                  r->run, r->k,
                  litryn_line_compose_shape_cluster(r->run, j - r->run->first_cluster));
    c.run = (litryn_u32)(c.run + p->delta[LITRYN_LINE_COMPOSE_RUNS]);
    c.display_start += p->delta[LITRYN_LINE_COMPOSE_BYTES];
    c.logical_start += p->logical;
    c.first_glyph = (litryn_u32)(c.first_glyph + p->delta[LITRYN_LINE_COMPOSE_GLYPHS]);
    c.first_mapping = (litryn_u32)(c.first_mapping + p->delta[LITRYN_LINE_COMPOSE_MAPPINGS]);
    if (c.bidi_run != UINT32_MAX)
    {
        c.bidi_run = (litryn_u32)(c.bidi_run + p->delta[LITRYN_LINE_COMPOSE_BIDI]);
    }
    return c;
}

static inline litryn_line_compose_mapping
litryn_line_compose_mapping_at(const litryn_line_compose_view *v, size_t i)
{
    if (v->mappings)
    {
        return v->mappings[i];
    }
    const litryn_line_compose_piece *p =
        litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_MAPPINGS, i);
    litryn_line_compose_mapping m = p->mappings[i - p->delta[LITRYN_LINE_COMPOSE_MAPPINGS]];
    m.line += p->delta[LITRYN_LINE_COMPOSE_LINES];
    m.display_start += p->delta[LITRYN_LINE_COMPOSE_BYTES];
    m.logical_start += p->logical;
    return m;
}

static inline litryn_typesetting_glyph
litryn_line_compose_glyph_at(const litryn_line_compose_view *v, size_t i)
{
    if (v->glyph_array)
    {
        return v->glyph_array[i];
    }
    const litryn_line_compose_piece *p = litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_GLYPHS, i);
    litryn_typesetting_glyph g =
        litryn_line_compose_chunk_glyph(p, i - p->delta[LITRYN_LINE_COMPOSE_GLYPHS]);
    g.cluster = (litryn_u32)(g.cluster + p->delta[LITRYN_LINE_COMPOSE_CLUSTERS]);
    return g;
}

/* Reads glyphs mostly in order: finds the run holding a glyph (or the piece, when its records are
 * the chunk's own) once, and reads the glyphs up to its end from it. Equal to
 * litryn_line_compose_glyph_at. */
typedef struct litryn_line_compose_glyph_reader
{
    const litryn_line_compose_view *view;
    litryn_glyph_span glyphs; /* The view's glyph start, as the run or piece holds. */
    size_t start, end;        /* The glyphs it holds. */
    litryn_u32 shift;         /* What makes their cluster numbers the view's. */
} litryn_line_compose_glyph_reader;

static inline litryn_line_compose_glyph_reader
litryn_line_compose_read_glyphs(const litryn_line_compose_view *v)
{
    return (litryn_line_compose_glyph_reader){.view = v};
}

static inline litryn_typesetting_glyph
litryn_line_compose_read_glyph(litryn_line_compose_glyph_reader *r, size_t i)
{
    const litryn_line_compose_view *v = r->view;
    if (v->glyph_array)
    {
        return v->glyph_array[i];
    }
    if (i < r->start || i >= r->end)
    {
        const litryn_line_compose_piece *p =
            litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_GLYPHS, i);
        const size_t d = p->delta[LITRYN_LINE_COMPOSE_GLYPHS];
        const litryn_line_compose_run *run =
            p->shared
                ? &p->runs[litryn_line_compose_run_holding(p, LITRYN_LINE_COMPOSE_GLYPHS, i - d)]
                : NULL;
        r->start = run ? d + run->first_glyph : p->first[LITRYN_LINE_COMPOSE_GLYPHS];
        r->end = run ? r->start + run->glyph_count : p->end[LITRYN_LINE_COMPOSE_GLYPHS];
        litryn_u32 shift;
        r->glyphs = litryn_line_compose_run_glyphs(p, run, r->start - d, &shift);
        r->shift = (litryn_u32)(shift + p->delta[LITRYN_LINE_COMPOSE_CLUSTERS]);
    }
    litryn_typesetting_glyph g = litryn_glyph_span_at(&r->glyphs, i - r->start);
    g.cluster = (litryn_u32)(g.cluster + r->shift);
    return g;
}

/* Glyphs from i to the end of its run: a run's or a cluster's glyphs are together. Their cluster
 * numbers are not the view's: read one through litryn_line_compose_glyph_at. */
static inline litryn_glyph_span litryn_line_compose_glyphs(const litryn_line_compose_view *v,
                                                           size_t i)
{
    if (v->glyph_array || !v->piece_count)
    {
        /* None for a view with none. */
        return v->glyph_array ? litryn_glyph_span_of(v->glyph_array + i) : (litryn_glyph_span){0};
    }
    const litryn_line_compose_piece *p = litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_GLYPHS, i);
    litryn_u32 shift;
    return litryn_line_compose_chunk_glyphs(p, i - p->delta[LITRYN_LINE_COMPOSE_GLYPHS], &shift);
}

/* Glyphs of the cluster just read by r (no bytes for none). They belong to the same run. As with
 * litryn_line_compose_glyphs, their cluster numbers are not the view's. */
static inline litryn_glyph_span
litryn_line_compose_read_cluster_glyphs(const litryn_line_compose_reader *r,
                                        const litryn_line_compose_cluster *c)
{
    if (!c->glyph_count)
    {
        return (litryn_glyph_span){0};
    }
    const litryn_line_compose_piece *p = r->piece;
    if (!p || r->view->glyph_array)
    {
        return litryn_line_compose_glyphs(r->view, c->first_glyph);
    }
    litryn_u32 shift;
    return litryn_line_compose_run_glyphs(
        p, r->run, c->first_glyph - p->delta[LITRYN_LINE_COMPOSE_GLYPHS], &shift);
}

/* Display bytes from i to the end of its piece: a line's bytes are in one piece. */
static inline const unsigned char *litryn_line_compose_text(const litryn_line_compose_view *v,
                                                            size_t i)
{
    if (v->display_utf8 || !v->piece_count)
    {
        return v->display_utf8 ? v->display_utf8 + i : NULL; /* NULL for a view with none. */
    }
    const litryn_line_compose_piece *p = litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_BYTES, i);
    return p->bytes + (i - p->delta[LITRYN_LINE_COMPOSE_BYTES]);
}

/* Visual cluster i: the cluster it shows. */
static inline size_t litryn_line_compose_visual_at(const litryn_line_compose_view *v, size_t i)
{
    if (v->visual_clusters)
    {
        return v->visual_clusters[i].cluster;
    }
    const litryn_line_compose_piece *p = litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_VISUAL, i);
    const size_t at = i - p->delta[LITRYN_LINE_COMPOSE_VISUAL];
    return (litryn_u32)((p->visual ? p->visual[at].cluster : at) +
                        p->delta[LITRYN_LINE_COMPOSE_CLUSTERS]);
}

/* A run: its record, whose numbers are the chunk's, and those numbers as the view's. */
typedef struct litryn_line_compose_run_ref
{
    const litryn_line_compose_run *record;
    size_t line, display_start, first_glyph, first_cluster, measurement_fragment;
} litryn_line_compose_run_ref;

static inline litryn_line_compose_run_ref
litryn_line_compose_piece_run(const litryn_line_compose_piece *p, const litryn_line_compose_run *r)
{
    return (litryn_line_compose_run_ref){
        .record = r,
        .line = r->line + p->delta[LITRYN_LINE_COMPOSE_LINES],
        .display_start = r->display_start + p->delta[LITRYN_LINE_COMPOSE_BYTES],
        .first_glyph = r->first_glyph + p->delta[LITRYN_LINE_COMPOSE_GLYPHS],
        .first_cluster = r->first_cluster + p->delta[LITRYN_LINE_COMPOSE_CLUSTERS],
        .measurement_fragment = r->measurement_fragment + p->fragments};
}

static inline litryn_line_compose_run_ref
litryn_line_compose_run_at(const litryn_line_compose_view *v, size_t i)
{
    if (v->runs)
    {
        const litryn_line_compose_run *r = &v->runs[i];
        return (litryn_line_compose_run_ref){.record = r,
                                             .line = r->line,
                                             .display_start = r->display_start,
                                             .first_glyph = r->first_glyph,
                                             .first_cluster = r->first_cluster,
                                             .measurement_fragment = r->measurement_fragment};
    }
    const litryn_line_compose_piece *p = litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_RUNS, i);
    const litryn_line_compose_run *r = &p->runs[i - p->delta[LITRYN_LINE_COMPOSE_RUNS]];
    return litryn_line_compose_piece_run(p, r);
}

/* Line i of a piece's chunk, numbered as the view numbers it. */
static inline litryn_line_compose_line
litryn_line_compose_piece_line(const litryn_line_compose_piece *p, size_t i)
{
    litryn_line_compose_line l = p->lines[i - p->delta[LITRYN_LINE_COMPOSE_LINES]];
    l.paragraph += p->input_paragraphs;
    l.logical_start += p->logical;
    l.consumed_boundary += p->logical;
    l.display_start += p->delta[LITRYN_LINE_COMPOSE_BYTES];
    l.first_run += p->delta[LITRYN_LINE_COMPOSE_RUNS];
    l.first_mapping += p->delta[LITRYN_LINE_COMPOSE_MAPPINGS];
    l.first_bidi_run += p->delta[LITRYN_LINE_COMPOSE_BIDI];
    l.first_visual_cluster += p->delta[LITRYN_LINE_COMPOSE_VISUAL];
    if (p->origin.making)
    {
        l.origin = litryn_line_origin_on(p->origin, i - p->first[LITRYN_LINE_COMPOSE_LINES]);
    }
    return l;
}

/* Line i of the view; i is in range. */
static inline litryn_line_compose_line
litryn_line_compose_line_at(const litryn_line_compose_view *v, size_t i)
{
    if (v->line_array)
    {
        return v->line_array[i];
    }
    return litryn_line_compose_piece_line(litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_LINES, i),
                                          i);
}

/* Paragraph record i of the view; i is in range. */
static inline litryn_lineflow_paragraph
litryn_line_compose_paragraph_at(const litryn_line_compose_view *v, size_t i)
{
    if (v->paragraph_array)
    {
        return v->paragraph_array[i];
    }
    const litryn_line_compose_piece *p =
        litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_PARAGRAPHS, i);
    litryn_lineflow_paragraph r = p->paragraphs[i - p->delta[LITRYN_LINE_COMPOSE_PARAGRAPHS]];
    r.input_paragraph += p->input_paragraphs;
    r.first_line += p->delta[LITRYN_LINE_COMPOSE_LINES];
    return r;
}

/* Bidi run i of the view; i is in range. */
static inline litryn_line_compose_bidi_run
litryn_line_compose_bidi_at(const litryn_line_compose_view *v, size_t i)
{
    if (v->bidi_array)
    {
        return v->bidi_array[i];
    }
    const litryn_line_compose_piece *p = litryn_line_compose_seek(v, LITRYN_LINE_COMPOSE_BIDI, i);
    litryn_line_compose_bidi_run r = p->bidi_runs[i - p->delta[LITRYN_LINE_COMPOSE_BIDI]];
    r.line += p->delta[LITRYN_LINE_COMPOSE_LINES];
    r.logical_start += p->logical;
    r.first_visual_cluster += p->delta[LITRYN_LINE_COMPOSE_VISUAL];
    return r;
}

/* Reads lines mostly in order: finds the piece holding a line once, and reads the lines up to its
 * end from it. Equal to litryn_line_compose_line_at. */
typedef struct litryn_line_compose_line_reader
{
    const litryn_line_compose_view *view;
    const litryn_line_compose_piece *piece;
    size_t start, end; /* The lines the piece holds. */
} litryn_line_compose_line_reader;

static inline litryn_line_compose_line_reader
litryn_line_compose_lines_read(const litryn_line_compose_view *v)
{
    return (litryn_line_compose_line_reader){.view = v};
}

/* The piece holding line i, once the view has pieces. */
static inline const litryn_line_compose_piece *
litryn_line_compose_reader_piece(litryn_line_compose_line_reader *r, size_t i)
{
    if (!r->piece || i < r->start || i >= r->end)
    {
        const litryn_line_compose_piece *p =
            litryn_line_compose_seek(r->view, LITRYN_LINE_COMPOSE_LINES, i);
        r->piece = p;
        r->start = p->first[LITRYN_LINE_COMPOSE_LINES];
        r->end = p->end[LITRYN_LINE_COMPOSE_LINES];
    }
    return r->piece;
}

static inline litryn_line_compose_line
litryn_line_compose_read_line(litryn_line_compose_line_reader *r, size_t i)
{
    if (r->view->line_array)
    {
        return r->view->line_array[i];
    }
    return litryn_line_compose_piece_line(litryn_line_compose_reader_piece(r, i), i);
}

/* Number of visual clusters before line i, including i == line_count.
 * Empty lines share a boundary. Consecutive lines partition visual order
 * even when a piece was taken from another composition. */
static inline size_t litryn_line_compose_visual_before(litryn_line_compose_line_reader *r, size_t i)
{
    return i == r->view->line_count ? r->view->visual_cluster_count
                                    : litryn_line_compose_read_line(r, i).first_visual_cluster;
}

/* Line i's paragraph alone, as litryn_line_compose_read_line gives it. */
static inline size_t litryn_line_compose_read_paragraph(litryn_line_compose_line_reader *r,
                                                        size_t i)
{
    if (r->view->line_array)
    {
        return r->view->line_array[i].paragraph;
    }
    const litryn_line_compose_piece *p = litryn_line_compose_reader_piece(r, i);
    return p->lines[i - p->delta[LITRYN_LINE_COMPOSE_LINES]].paragraph + p->input_paragraphs;
}

/* Complete owned display artifact, borrowing only linebreak -> typesetting ->
 * itemization -> typography -> authored. No intermediate patch lifetime escapes.
 * Callbacks may be NULL for safe-only input; deferred input reports refusal when
 * its callback is absent. Existing callback immutability/token rules apply.
 * Operational failure preserves *out; semantic failure publishes NULL. */
litryn_result litryn_line_compose_build(litryn_allocator allocator,
                                        const litryn_line_compose_request *request,
                                        litryn_line_compose_report *out);
/* Replay an explicit complete plan. Automatic entries must have been authorized
 * against the same immutable hyphenation chain by the optimizer; this lower layer
 * validates topology and transforms, not external candidate provenance. */
litryn_result litryn_line_compose_build_plan(litryn_allocator allocator,
                                             const litryn_line_compose_request *request,
                                             const litryn_line_plan *plan,
                                             litryn_line_compose_report *out);

/* By how much the records of lines a composition kept of an earlier one moved in each numbering but
 * the lines' own: clusters, measurement fragments, glyphs, mappings, display bytes and logical
 * offsets. Modular: a moved index is the old one plus it. */
typedef struct litryn_line_compose_shift
{
    size_t clusters, fragments, glyphs, mappings, bytes, logical;
} litryn_line_compose_shift;

/* What a build kept of the result whose lines it took (litryn_line_compose_reuse), so
 * that what was made from that result can be carried over without checking each record again
 * (PUBLISHING "Proportionate updates"). Valid as long as the result it was read from. */
typedef struct litryn_line_compose_patch
{
    litryn_u64 stamp; /* The request's. */
    /* The stamp of the first of the builds whose lines this one's equal, each of the later ones
     * having kept every line of the one before it in place: what was made from that first build
     * fits this one's lines. Zero when the stamp is. */
    litryn_u64 origin;
    /* The patched result's stamp before this build; zero when this build patched nothing or
     * either stamp is absent. Only then are the fields below set. */
    litryn_u64 from;
    litryn_u64 from_origin; /* The patched result's origin. */
    /* The paragraphs and the lines this result does not take from the patched one, or takes under
     * another origin (litryn_line_origin): each gap between two runs, before the first and past the
     * last holds that one's in their order. A paragraph in a run has the lines it keeps in the gaps
     * beside it, and further runs of no paragraphs where it keeps lines between. A run of none
     * before and none now parts gaps whose records moved by different amounts. */
    litryn_paragraph_stretches made;
    /* By how much gap k's records moved: one more than the runs, unsaid for a gap of none. */
    const litryn_line_compose_shift *shift;
} litryn_line_compose_patch;

litryn_result litryn_line_compose_patch_get(const litryn_line_compose_result *,
                                            litryn_line_compose_patch *);
/* The change of lines from the result stamped previous. This may reach across builds
 * that did not publish the lines, or describe the origin of lines kept in place since.
 * Borrowed from this result. NULL without a change known from previous. */
const litryn_line_compose_patch *litryn_line_compose_patch_from(const litryn_line_compose_result *,
                                                                litryn_u64 previous);
/* A result's pieces, one when all its lines are its own, as a view with its counts of lines and
 * paragraphs for the accessors by record. */
litryn_line_compose_view litryn_line_compose_pieces(const litryn_line_compose_result *);
/* A result is reference counted: retain adds a holder, destroy removes one and frees the last. */
void litryn_line_compose_retain(litryn_line_compose_result *result);
/* What a stage made of the lines the result's own build composed, or NULL. */
const litryn_line_records *litryn_line_compose_records(const litryn_line_compose_result *result,
                                                       litryn_line_stage stage);
/* Gives a result without them a stage's records of those lines, to go with it. */
void litryn_line_compose_keep_records(const litryn_line_compose_result *result,
                                      litryn_line_stage stage, litryn_line_records *records);

/* A line where the build that composed it has it: line `line` of `chunk`'s own. */
typedef struct litryn_line_compose_own
{
    const litryn_line_compose_result *chunk;
    size_t line;
} litryn_line_compose_own;

/* Where line `line` of the result, one of its lines, is. */
litryn_line_compose_own litryn_line_compose_own_line(const litryn_line_compose_result *result,
                                                     size_t line);
/* The run record (run_record.h) that stands there, whose first line it is, or NULL. */
struct litryn_run_record;
const struct litryn_run_record *litryn_line_compose_run_record(const litryn_line_compose_own *);
/* Puts one there, in place of any, with a reference that `drop` gives back when another takes its
 * place or the lines go. A failure leaves what there was, and the reference with the caller. */
litryn_result litryn_line_compose_keep_run(const litryn_line_compose_own *,
                                           const struct litryn_run_record *record,
                                           void (*drop)(const struct litryn_run_record *));
bool litryn_line_compose_same_allocator(const litryn_line_compose_result *result,
                                        litryn_allocator allocator);
void litryn_line_compose_destroy(litryn_line_compose_result *result);
/* Whether two compositions hold equal records, read through the accessors: the oracle for a
 * composition whose paragraphs are pieces of earlier ones against a fresh, flat build. */
bool litryn_line_compose_equal(const litryn_line_compose_result *a,
                               const litryn_line_compose_result *b);
litryn_result litryn_line_compose_get(const litryn_line_compose_result *result,
                                      litryn_line_compose_view *out);

/* Fixed letter spacing (LANGUAGE §6, `tracking`), its own contribution to every width, never
 * scaled by glyph scaling or justification. A run's amount is its key's em coefficient of its
 * materialized size, rounded once (zero for none). It follows each tracked cluster: a cluster with
 * a glyph advance, other than a word space (U+0020), a tab or a drop cap's letter, and other than
 * its line's last tracked cluster in logical order, so neither of a line's edges takes any
 * (litryn_fixed_tracking_amount is in shaped_fragment.h). */
/* Whether a run asks for fixed letter spacing. */
bool litryn_fixed_tracking_asked(const litryn_line_compose_run *run);
/* A line's runs first_run to first_run + run_count of view v: their fixed letter spacing, and the
 * line's last tracked cluster (SIZE_MAX for none), which takes none. A line whose runs ask for
 * none sums nothing and leaves *last SIZE_MAX. */
litryn_result litryn_fixed_tracking_line(const litryn_line_compose_view *v, size_t first_run,
                                         size_t run_count, litryn_layout_unit *total, size_t *last);
/* One cluster's fixed letter spacing, given its line's last tracked cluster. */
litryn_result litryn_fixed_tracking_cluster(const litryn_line_compose_view *v, size_t cluster,
                                            size_t last, litryn_layout_unit *out);

/* Desired spacing (LANGUAGE §6), its own contribution to every width of every line, justified
 * or not. A word space (a cluster displaying one U+0020, not a tab) other than one suppressed at
 * its line's end takes its run's desired word spacing (litryn_desired_space_amount). A cluster and
 * the next one of its line, in logical order, both eligible (litryn_desired_letter_eligible) and of
 * one class (litryn_desired_pair), take their runs' desired letter spacing once, after the first.
 * One cluster's two amounts, given the end of its line's clusters and whether it is suppressed. */
litryn_result litryn_desired_cluster(const litryn_line_compose_view *v, size_t cluster,
                                     size_t line_end, bool suppressed, litryn_layout_unit *word,
                                     litryn_layout_unit *letter);
/* Clusters [first, end) of a line: the sum of their amounts, those from `suppressed` on (the
 * line's suppressed suffix; `end` for none) taking no word spacing. */
litryn_result litryn_desired_line(const litryn_line_compose_view *v, size_t first, size_t end,
                                  size_t suppressed, litryn_layout_unit *out);
#endif
