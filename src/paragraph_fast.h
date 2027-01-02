#ifndef LITRYN_PARAGRAPH_FAST_H
#define LITRYN_PARAGRAPH_FAST_H

#include "lineflow_internal.h"
#include "paragraph_optimizer_internal.h"

/* Internal to the fast search and its spacing index. */
typedef struct space_point
{
    litryn_layout_unit stretch_before, stretch_after, shrink_before, shrink_after;
    size_t bad_before, bad_after, suffix;
    size_t unsuppressed_before, unsuppressed_after, suppressed_before, suppressed_after;
    /* One past the last cluster so far: with a glyph that advances backward (a dropped space's
     * too); at another level than its paragraph's (embedded), or whose characters are not exactly
     * its own; at the paragraph's level; and that keeps its level wherever a line ends (UAX #9,
     * rule L1). */
    size_t negative, invalid, based, keeps;
    /* The first cluster that L1 gives the paragraph's level in a line that ends after this one, one
     * past this for none. */
    size_t reset;
    bool ordinary, whole;
    litryn_u16 flags;
    /* A space between two pieces of inline maths (litryn_typesetting_run.math_gap): a line
     * breaking after it discards it, as it suppresses ordinary spaces; it is its own suffix. */
    bool discarded;
    litryn_spacing_capacity capacity;
    litryn_tracking_intrinsic_cluster *original; /* Read as it is first asked for (original_at). */
} space_point;

/* Prefix totals may exceed one candidate's layout-unit range, especially in a
 * ragged final suffix. Two portable limbs prevent setup-only false overflow.
 * Narrow only the actual queried line capacity; no saturation or approximation. */
typedef struct tracking_total
{
    litryn_u64 low, high;
} tracking_total;

/* Only a paragraph with adjustable tracking needs pair totals. */
typedef struct tracking_point
{
    tracking_total stretch, shrink;
    litryn_u64 uncertified;
} tracking_point;

static inline litryn_result tracking_total_add(tracking_total *a, tracking_total z)
{
    litryn_u64 low = a->low + z.low;
    litryn_u64 carry = low < a->low;
    if (z.high > UINT64_MAX - a->high || carry > UINT64_MAX - a->high - z.high)
    {
        return LITRYN_ERROR_LIMIT;
    }
    a->high += z.high + carry;
    a->low = low;
    return LITRYN_OK;
}

/* What a shaped run, or several joined, gives its line's extents (certificate). */
typedef struct vertical_part
{
    litryn_paragraph_vertical extents;
    bool leads;
} vertical_part;

/* The vertical certificates of the paragraph `points` names. The floor's, once a line of it is
 * asked for (`asked`): what every line has, and `unled` where no run leads. And, where its lines
 * are searched by them (`indexed`), those of its runs, from run_first on: a mixed one (not
 * is_uniform) also keeps a range-maximum table, where level k (from 1) at levels + (k - 1) *
 * run_count holds, at i, the join of runs [i, i + 2^k), so any line's runs join in two reads.
 * `certified`: all those asked for are. */
typedef struct paragraph_vertical_facts
{
    litryn_paragraph_vertical floor, unled, uniform;
    bool asked, indexed, certified, is_uniform;
    size_t run_first, run_count;
    const vertical_part *runs, *levels;
} paragraph_vertical_facts;

/* One pass over adjacent pairs. No geometry or absolute offsets survive the pass. */
typedef struct original_cursor
{
    litryn_tracking_intrinsic_cluster previous;
    size_t next;
} original_cursor;

typedef struct litryn_optimizer_fast_index
{
    litryn_flow_engine *flow;
    bool flow_borrowed; /* The compose evaluator's, which outlives this index's use. */
    litryn_vector active, prepared, tracking_sides;
    size_t sides_before; /* The number of the first of tracking_sides: no number comes twice. */
    /* A scaled_run for each run of the text, one flag for each, set once it is made with those of
     * its row, and the row whose were made last (litryn_optimizer_scaling_of). */
    litryn_vector scaled_runs, scaled_made;
    litryn_blocks_place scaled_row;
    /* Whether the glyph scaling of all the paragraph's runs is certified, and the widest of their
     * limits: told with its spaces. */
    bool scaling_certified;
    litryn_font_expansion_limit widest_scaling;
    /* The paragraph whose entries the arrays above and the points below hold (SIZE_MAX none): they
     * are built when a paragraph starts to search, as only searching reads them and every reader
     * stays inside one line. The points cover one interval [first, end).
     * Original cluster records are filled only when read, in reserved storage. */
    size_t points;
    litryn_flow_spacing spacing;
    paragraph_vertical_facts vertical;
    size_t first, end;
    size_t row, rows, from, to;
    struct space_place *places;
    space_point *entries;
    tracking_point *pairs;
    bool originals; /* Its points' are read. */
    litryn_text_itemization_view items;
    litryn_text_cursor cursor;
    litryn_layout_unit widest;
    litryn_vector blocks; /* cluster_block: the runs' storage, carved in order and reused. */
    size_t block_at;      /* The block being carved, */
    size_t block_used;    /* and the bytes taken of it. */
    /* The search's resumption (PARAGRAPH_OPTIMIZATION "Resumed search"); with reuse_verify, a
     * resumed search's selection (`cold`) and checkpoints (`layout`), which the search from the
     * paragraph's start is checked against. */
    litryn_optimizer_resumption resumption;
    litryn_vector cold, layout;
    /* What the compressed width can lose on extending any line (dead_start). */
    litryn_layout_unit fall;
    bool bounded;
} litryn_optimizer_fast_index;

static inline litryn_result add(int64_t a, int64_t z, int64_t *out)
{
    if ((z > 0 && a > INT64_MAX - z) || (z < 0 && a < INT64_MIN - z))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + z;
    return LITRYN_OK;
}

static inline litryn_result tracking_geometry(void *user, const litryn_shaped_fragment *f,
                                              size_t run)
{
    (void)run;
    *(litryn_shaped_fragment *)user = *f;
    return LITRYN_OK;
}

/* Rounding a joined line's glyph scaling can gain over its parts': each run's capacity is its
 * measured slice's floor, and one slice joining two measures within rounding of their sum. */
#define EXPANSION_JOIN_MARGIN ((litryn_layout_unit)8)

/* Each point lasts through the search, including retries. */
litryn_result litryn_optimizer_point_storage(litryn_optimizer_fast_index *f, size_t count,
                                             size_t width, size_t alignment, void **out);
litryn_result litryn_optimizer_original_pair(litryn_optimizer_builder *b, size_t i,
                                             original_cursor *cursor,
                                             litryn_tracking_intrinsic_certificate *cert);
/* The certificate of run `run`'s glyph scaling, asked for with those of its row's runs when the
 * first of them is read; that of a run none is certified for where no policy certifies any. */
litryn_result litryn_optimizer_scaling_of(litryn_optimizer_builder *b, size_t run,
                                          litryn_font_expansion_intrinsic_certificate *out);
litryn_result litryn_optimizer_index_spaces(litryn_optimizer_builder *b, bool keep);
void litryn_optimizer_read_points(const litryn_optimizer_builder *b, size_t i);
/* What a search certifies of the space at a cluster of the text, outside one: no paragraph's points
 * are held. */
litryn_result litryn_optimizer_certified_space(litryn_optimizer_builder *b, size_t cluster,
                                               litryn_spacing_capacity *out);

#endif
