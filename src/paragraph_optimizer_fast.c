#include "font_expansion_internal.h"
#include "lineflow_internal.h"
#include "paragraph_optimizer_internal.h"
#include "paragraph_score.h"
#include "tracking_internal.h"

typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_candidate candidate;
typedef litryn_optimizer_state state;
typedef litryn_optimizer_evaluated evaluated;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Exceeds the rounding of joining two measured ranges, so a retirement inequality
 * stays strict in exact layout units along every exchange link. A line's width rounds each
 * measurement group once, a patch's glyphs joined with its run's slice (PARAGRAPH_OPTIMIZATION
 * "Measurement groups"); splitting the line from i to d at m splits one group, the patches at i
 * and d standing on both sides, so with advances of one sign the parts still sum to within one
 * unit of the whole. */
#define RETIREMENT_MARGIN ((litryn_layout_unit)4)

typedef struct space_point
{
    litryn_layout_unit stretch_before, stretch_after, shrink_before, shrink_after;
    size_t bad_before, bad_after, suffix;
    size_t unsuppressed_before, unsuppressed_after, suppressed_before, suppressed_after;
    bool ordinary;
    /* A space between two pieces of inline maths (litryn_typesetting_run.math_gap): a line
     * breaking after it discards it, as it suppresses ordinary spaces; it is its own suffix. */
    bool discarded;
    litryn_spacing_capacity capacity;
} space_point;

typedef struct active_group
{
    size_t byte, first, count, best;
    litryn_u64 score, overflow;
    litryn_u32 parts; /* With score, a componentwise ceiling: at least every state's. */
    size_t automatic, discretionaries, lines;
    bool folded, guard;
    bool shared;   /* Its states have one future, and `best` is set (frontier). */
    bool midpoint; /* An older group retired against this boundary. */
    bool retiring; /* Retired at the destination being searched (search_segment). */
    /* Retiring: the least overflow its states' lines to the destination have (dead_start). */
    litryn_u64 retiring_overflow;
    /* Parked (dead_start): no line from it to a base end (dead_end) is admitted, as each
     * overflows by at least parked_bound. */
    bool parked;
    litryn_layout_unit parked_bound;
    size_t best_lines; /* Its candidate's (the root's line count for the root group). */
} active_group;

/* What a shaped run, or several joined, gives its line's extents (certificate). */
typedef struct vertical_part
{
    litryn_paragraph_vertical extents;
    bool leads;
} vertical_part;

/* A paragraph's vertical certificates. A mixed one (not is_uniform) also keeps a range-maximum
 * table over its runs [run_first, run_first + run_count): level k (from 1) at levels + (k - 1) *
 * run_count holds, at i, the join of runs [i, i + 2^k), so any line's runs join in two reads. */
typedef struct paragraph_vertical_facts
{
    litryn_paragraph_vertical floor, unled, uniform;
    bool certified, is_uniform;
    size_t run_first, run_count;
    const vertical_part *levels;
} paragraph_vertical_facts;

/* Only selections made by the fast search have an intrinsic expansion
 * interval to verify. Kept plans and ordinary selections have no entry. */
typedef struct expansion_selection
{
    size_t line;
    litryn_optimizer_range range;
} expansion_selection;

typedef struct prepared_selection
{
    size_t line;
    litryn_compose_prepared_boundary *boundary;
    litryn_compose_prepared_use use;
} prepared_selection;

/* Prefix totals may exceed one candidate's layout-unit range, especially in a
 * ragged final suffix. Two portable limbs prevent setup-only false overflow.
 * Narrow only the actual queried line capacity; no saturation or approximation. */
typedef struct tracking_total
{
    litryn_u64 low, high;
} tracking_total;

typedef struct tracking_point
{
    litryn_tracking_intrinsic_cluster cluster;
    tracking_total stretch, shrink;
    size_t bad_before, bad_after, uncertified;
    size_t negative_glyphs_before, negative_glyphs_after;
    /* `identity`: cluster holds this original cluster at its own level, which a patch's space
     * matches to borrow its certificate. `valid`: also at its paragraph's level, as the visual
     * joins of tracking and fitting assume. */
    bool identity, valid;
} tracking_point;

typedef struct tracking_side
{
    litryn_tracking_intrinsic_cluster first, last;
    tracking_total stretch, shrink;
    size_t count;
    litryn_layout_unit space_stretch, space_shrink;
    bool valid, spacing_valid;
    /* Desired spacing (LANGUAGE §6) of the piece's own clusters, as composition sets it (its
     * suppressed suffix taking no word spacing), and its first and last clusters' letter classes,
     * which pair with the clusters it joins. */
    bool desired_valid;
    litryn_layout_unit desired;
    litryn_desired_class desired_first, desired_last;
} tracking_side;

typedef struct litryn_optimizer_fast_index
{
    litryn_flow_engine *flow;
    bool flow_borrowed; /* The compose evaluator's, which outlives this index's use. */
    litryn_vector active, prepared, selected, expansion, tracking_sides, expansion_selections;
    litryn_vector run_vertical, paragraph_vertical;
    /* The paragraph whose entries the arrays above and the points below hold (SIZE_MAX none):
     * they are built when a paragraph starts to search, as only searching reads them and every
     * reader stays inside one line; the next paragraph's points take their storage over. Space
     * and tracking points are cluster_run entries, ordered by cluster. */
    size_t points;
    bool vertical; /* Its lines' vertical metrics too. */
    litryn_vector space_runs, tracking_runs;
    size_t space_cursor, tracking_cursor; /* The run of the last read. */
    litryn_vector blocks; /* cluster_block: the runs' storage, carved in order and reused. */
    size_t block_at;      /* The block being carved, */
    size_t block_used;    /* and the bytes taken of it. */
    /* What the selected lines' check (litryn_optimizer_fast_verify) reads of the searched
     * paragraphs' space points once their storage is reused: kept_space, ordered by cluster,
     * for each cluster with capacity. */
    litryn_vector spaces;
    /* Boundaries prepared while searching the paragraph `points` names (prepared), and those
     * earlier paragraphs selected (kept, freed with the index): `selected` entries from
     * selected_kept on name boundaries of the first list. */
    litryn_vector kept;
    size_t selected_kept;
    /* The segment being searched, from its start (prepare_candidate's), and its resumption
     * (PARAGRAPH_OPTIMIZATION "Resumed search"); with reuse_verify, a resumed search's selection
     * (`cold`) and checkpoints (`layout`), which the search from the paragraph's start is checked
     * against. */
    size_t segment_start;
    litryn_optimizer_resumption resumption;
    litryn_vector cold, layout;
    /* The dead-start bound (dead_bound) of paragraph dead_paragraph (SIZE_MAX none), from its
     * first cluster dead_first: the bound's value at each cluster (dead_value) and its least at
     * that cluster or after (dead_least), and the widest cluster (dead_widest); dead_usable false
     * where no bound applies. */
    litryn_vector dead_value, dead_least;
    size_t dead_paragraph, dead_first;
    litryn_layout_unit dead_widest;
    bool dead_usable;
} litryn_optimizer_fast_index;

typedef struct cluster_block
{
    void *data;
    size_t size;
} cluster_block;

typedef struct kept_space
{
    size_t cluster;
    litryn_spacing_capacity capacity;
} kept_space;

#define CLUSTER_BLOCK_BYTES ((size_t)1 << 20)

typedef struct cluster_run
{
    size_t first, end; /* Clusters [first, end), entries of `width` bytes from data. */
    void *data;
} cluster_run;

/* Entry i of points kept by runs, or NULL when no searched paragraph holds cluster i. */
static void *cluster_entry(const litryn_vector *runs, size_t *cursor, size_t width, size_t i)
{
    const cluster_run *r = runs->data;
    size_t k = *cursor;
    if (k >= runs->length || i < r[k].first || i >= r[k].end)
    {
        size_t lo = 0;
        size_t hi = runs->length;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (r[mid].end <= i)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        if (lo == runs->length || i < r[lo].first)
        {
            return NULL;
        }
        *cursor = k = lo;
    }
    return (unsigned char *)r[k].data + (i - r[k].first) * width;
}

/* bytes at align from block *block_at, else from the next block, which is made (or remade
 * larger) when it cannot hold them: storage that never moves while its paragraph searches. */
static litryn_result cluster_carve(litryn_vector *blocks, size_t *block_at, size_t *used,
                                   size_t bytes, size_t align, void **out)
{
    cluster_block *b = blocks->data;
    size_t k = *block_at;
    size_t at = k < blocks->length ? (*used + align - 1) / align * align : 0;
    if (k >= blocks->length || at > b[k].size || bytes > b[k].size - at)
    {
        k = k < blocks->length ? k + 1 : 0;
        at = 0;
        if (k == blocks->length || b[k].size < bytes)
        {
            const size_t size = bytes > CLUSTER_BLOCK_BYTES ? bytes : CLUSTER_BLOCK_BYTES;
            TRY(litryn_vector_reserve(blocks, blocks->length + 1));
            b = blocks->data;
            cluster_block made = {NULL, size};
            TRY(litryn_allocate(blocks->allocator, size, _Alignof(max_align_t), &made.data));
            if (k == blocks->length)
            {
                TRY(litryn_vector_append(blocks, &made, 1)); /* Reserved: cannot fail. */
            }
            else
            {
                litryn_deallocate(blocks->allocator, b[k].data, b[k].size, _Alignof(max_align_t));
                b[k] = made;
            }
        }
    }
    *block_at = k;
    *out = (unsigned char *)((cluster_block *)blocks->data)[k].data + at;
    *used = at + bytes;
    return LITRYN_OK;
}

static void cluster_blocks_destroy(litryn_vector *blocks)
{
    const cluster_block *b = blocks->data;
    for (size_t k = 0; k < blocks->length; ++k)
    {
        litryn_deallocate(blocks->allocator, b[k].data, b[k].size, _Alignof(max_align_t));
    }
    litryn_vector_destroy(blocks);
}

/* Room for clusters [first, end) of one paragraph not yet kept, written by the caller. */
static litryn_result cluster_entries(litryn_vector *blocks, size_t *block_at, size_t *used,
                                     litryn_vector *runs, size_t width, size_t align, size_t first,
                                     size_t end, void **out)
{
    if (end - first > SIZE_MAX / width || align > _Alignof(max_align_t))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(runs, runs->length + 1));
    cluster_run *r = runs->data;
    size_t k = runs->length;
    while (k && r[k - 1].first >= end)
    {
        --k;
    }
    if (k && r[k - 1].end > first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Overlapping ranges: a paragraph kept twice. */
    }
    void *data = NULL;
    TRY(cluster_carve(blocks, block_at, used, (end - first) * width, align, &data));
    for (size_t j = runs->length; j > k; --j) /* Searched in order: almost always none. */
    {
        r[j] = r[j - 1];
    }
    r[k] = (cluster_run){first, end, data};
    ++runs->length;
    *out = data;
    return LITRYN_OK;
}

#define SPACE_AT(b, i) \
    ((const space_point *)cluster_entry(&(b)->fast->space_runs, &(b)->fast->space_cursor, \
                                        sizeof(space_point), (i)))
#define TRACKING_AT(b, i) \
    ((const tracking_point *)cluster_entry(&(b)->fast->tracking_runs, &(b)->fast->tracking_cursor, \
                                           sizeof(tracking_point), (i)))

static litryn_result add(int64_t a, int64_t z, int64_t *out)
{
    if ((z > 0 && a > INT64_MAX - z) || (z < 0 && a < INT64_MIN - z))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + z;
    return LITRYN_OK;
}

static litryn_result tracking_total_add(tracking_total *a, tracking_total z)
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

static litryn_result tracking_total_difference(tracking_total a, tracking_total z,
                                               tracking_total *out)
{
    litryn_u64 borrow = a.low < z.low;
    if (a.high < z.high || a.high - z.high < borrow)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (tracking_total){.low = a.low - z.low, .high = a.high - z.high - borrow};
    return LITRYN_OK;
}

static litryn_result tracking_total_narrow(tracking_total a, litryn_layout_unit *out)
{
    if (a.high || a.low > INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_layout_unit)a.low;
    return LITRYN_OK;
}

static litryn_tracking_intrinsic_cluster intrinsic_cluster(const litryn_shaped_cluster *c)
{
    return (litryn_tracking_intrinsic_cluster){.display_utf8 = c->display_utf8,
                                               .display_length = c->display_length,
                                               .logical_start = c->logical_start,
                                               .logical_length = c->logical_length,
                                               .affinity =
                                                   (litryn_line_compose_affinity)c->affinity,
                                               .origin_mask = c->geometry.origin_mask,
                                               .key = c->geometry.key,
                                               .face = c->geometry.face,
                                               .script = c->geometry.script,
                                               .shaping_direction = c->geometry.shaping_direction,
                                               .final_direction = c->direction,
                                               .final_level = c->level,
                                               .units_per_em = c->geometry.units_per_em,
                                               .design_advance = c->geometry.design_advance,
                                               .natural_advance = c->geometry.base_advance,
                                               .left_glyph = c->left_glyph,
                                               .right_glyph = c->right_glyph};
}

static litryn_result tracking_pair(builder *b, size_t paragraph,
                                   litryn_tracking_intrinsic_cluster left,
                                   litryn_tracking_intrinsic_cluster right,
                                   litryn_tracking_intrinsic_certificate *out)
{
    litryn_tracking_intrinsic_request q = {
        .paragraph = paragraph, .linebreak = b->request->linebreak, .left = left, .right = right};
    *out = (litryn_tracking_intrinsic_certificate){0};
    TRY(b->options.tracking_intrinsic(b->options.tracking_intrinsic_user, &q, out));
    if (!litryn_tracking_capacity_valid(out->capacity) ||
        (!out->certified &&
         (out->capacity.adjustable || out->capacity.stretch || out->capacity.shrink)))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        out->certified = false;
        return LITRYN_OK;
    }
    b->report.interactive.tracking_certified_pairs += out->certified;
    b->report.interactive.tracking_uncertified_pairs += !out->certified;
    return LITRYN_OK;
}

static litryn_result tracking_geometry(void *user, const litryn_shaped_fragment *f, size_t run)
{
    (void)run;
    *(litryn_shaped_fragment *)user = *f;
    return LITRYN_OK;
}

/* The first scalar starting at or after logical, and the first break opportunity after it. */
static size_t scalar_at(const builder *b, size_t logical)
{
    size_t lo = 0;
    size_t hi = b->text.scalar_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_typesetting_scalar_at(&b->text, mid).logical_start < logical)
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

/* The first opportunity whose boundary is past `logical`: in the first paragraph whose last one is
 * past it, *at left at that paragraph. */
static size_t opportunity_after(const builder *b, size_t logical, litryn_linebreak_paragraph *at)
{
    size_t lo = 0;
    size_t hi = b->breaks.paragraph_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_linebreak_paragraph here = litryn_linebreak_paragraph_at(&b->breaks, mid);
        const size_t end =
            here.opportunity_count
                ? litryn_linebreak_paragraph_opportunity(&here, here.opportunity_count - 1)
                      .logical_boundary
                : here.logical_start;
        if (end <= logical)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo == b->breaks.paragraph_count)
    {
        return b->breaks.opportunity_count;
    }
    *at = litryn_linebreak_paragraph_at(&b->breaks, lo);
    const litryn_linebreak_paragraph *p = at;
    size_t first = 0;
    size_t last = p->opportunity_count;
    while (first < last)
    {
        const size_t mid = first + (last - first) / 2;
        if (litryn_linebreak_paragraph_opportunity(p, mid).logical_boundary <= logical)
        {
            first = mid + 1;
        }
        else
        {
            last = mid;
        }
    }
    return p->first_opportunity + first;
}

static bool tracking_indexed(const builder *b)
{
    return b->request->tracking_policy || b->request->fitting || b->request->desired ||
           b->options.reconstructed_spacing_intrinsic || b->options.discretionary_intrinsic;
}

/* Whether a paragraph's clusters are indexed for tracking: as tracking_indexed, except that
 * reconstruction alone needs them only where an ordinary break of the paragraph needs reshaping
 * (prepared_facts and litryn_optimizer_prefix_facts prepare no other base break), so a
 * paragraph without one costs no index. */
static bool paragraph_tracking_indexed(const builder *b, size_t paragraph)
{
    if (b->request->tracking_policy || b->request->fitting || b->request->desired ||
        b->options.discretionary_intrinsic)
    {
        return true;
    }
    if (!b->options.reconstructed_spacing_intrinsic || paragraph >= b->breaks.paragraph_count)
    {
        return false;
    }
    const litryn_linebreak_paragraph p_value = litryn_linebreak_paragraph_at(&b->breaks, paragraph);
    const litryn_linebreak_paragraph *p = &p_value;
    for (size_t o = 0; o < p->opportunity_count; ++o)
    {
        if (litryn_linebreak_paragraph_opportunity(p, o).safety ==
            LITRYN_LINEBREAK_REQUIRES_RESHAPE)
        {
            return true;
        }
    }
    return false;
}

/* The side summary a piece's cluster view was indexed in, if any. */
static const tracking_side *indexed_side(const builder *b, const litryn_compose_cluster_view *v)
{
    return v->clusters && v->cache_index < b->fast->tracking_sides.length
               ? &((const tracking_side *)b->fast->tracking_sides.data)[v->cache_index]
               : NULL;
}

/* A piece's desired spacing (LANGUAGE §6), by the rule litryn_desired_line applies to the
 * clusters composition makes of it: word spacing on each word space but its suppressed suffix,
 * letter spacing between adjacent eligible clusters of one class. Its first and last are logical,
 * as the original text's beside it are (litryn_flow_desired_class): a valid view holds one level,
 * and one at an odd level holds its clusters in physical order, its logical last first
 * (litryn_compose_prepared_index_clusters), so it is read from its end. */
static litryn_result piece_desired(builder *b, const litryn_compose_cluster_view *v,
                                   tracking_side *out)
{
    out->desired_valid = v->valid && v->clusters;
    const size_t kept = v->count - v->suppressed_count;
    const bool reversed = out->desired_valid && v->count && (v->clusters[0].level & 1);
    litryn_desired_class previous = {0};
    for (size_t i = 0; out->desired_valid && i < v->count; ++i)
    {
        const litryn_shaped_cluster *c = &v->clusters[reversed ? v->count - 1 - i : i];
        const litryn_shaped_fragment *g = &c->geometry;
        const litryn_desired_request q = {.paragraph = b->report.paragraph,
                                          .key = g->key,
                                          .face = g->face,
                                          .script = g->script,
                                          .shaping_direction = g->shaping_direction,
                                          .units_per_em = g->units_per_em};
        litryn_desired_spacing d = {0};
        TRY(b->request->desired(b->request->desired_user, &q, &d));
        const bool space = c->display_length == 1 && c->display_utf8[0] == 0x20;
        litryn_layout_unit amount = 0;
        if (space && i < kept)
        {
            TRY(litryn_desired_space_amount(g->design_advance, &g->key, g->units_per_em, d.word,
                                            &amount));
            TRY(add(out->desired, amount, &out->desired));
        }
        litryn_desired_class here = {0};
        bool eligible = false;
        if (d.letter)
        {
            TRY(litryn_desired_letter_eligible(&g->key, g->units_per_em, g->design_advance,
                                               c->logical_length && c->display_length && !space,
                                               g->origin_mask == LITRYN_FONT_EXPANSION_ORIGINAL,
                                               &eligible));
        }
        if (eligible)
        {
            here = (litryn_desired_class){.face = g->face,
                                          .units_per_em = g->units_per_em,
                                          .size = g->key.size,
                                          .letter = d.letter};
        }
        if (i)
        {
            TRY(litryn_desired_pair(&previous, &here, &amount));
            TRY(add(out->desired, amount, &out->desired));
        }
        else
        {
            out->desired_first = here;
        }
        out->desired_last = here;
        previous = here;
    }
    return LITRYN_OK;
}

/* Original cluster identities serve tracking, fitting and prepared-patch space
 * certificates, including discretionary LEFT patches that carry original spaces. One
 * paragraph's clusters [first, end): its totals start from zero, and readers take only
 * differences within a line. */
static litryn_result tracking_index(builder *b, size_t paragraph, size_t first, size_t end)
{
    if (!paragraph_tracking_indexed(b, paragraph) || first == end)
    {
        return LITRYN_OK;
    }
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(b->text.itemization, &text));
    litryn_text_cursor held = {0};
    size_t scalar = scalar_at(b, litryn_typesetting_cluster_at(&b->text, first).logical_start);
    size_t bad = 0;
    size_t uncertified = 0;
    size_t negative_glyphs = 0;
    litryn_linebreak_paragraph opportunity_paragraph = {0};
    size_t opportunity = opportunity_after(
        b, litryn_typesetting_cluster_at(&b->text, first).logical_start, &opportunity_paragraph);
    tracking_total stretch = {0};
    tracking_total shrink = {0};
    tracking_point *points = NULL;
    TRY(cluster_entries(&b->fast->blocks, &b->fast->block_at, &b->fast->block_used,
                        &b->fast->tracking_runs, sizeof(tracking_point), _Alignof(tracking_point),
                        first, end, (void **)&points));
    for (size_t i = first; i < end; ++i)
    {
        const litryn_typesetting_cluster c_value = litryn_typesetting_cluster_at(&b->text, i);
        const litryn_typesetting_cluster *c = &c_value;
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, c->run);
        const litryn_typesetting_run_view *r = &r_at;
        unsigned char base = litryn_typesetting_paragraph_at(&b->text, r->paragraph).base_level;
        bool barrier = false;
        while (opportunity < b->breaks.opportunity_count)
        {
            const litryn_linebreak_opportunity o =
                litryn_linebreak_opportunity_at(&b->breaks, &opportunity_paragraph, opportunity);
            if (o.logical_boundary > c->logical_start)
            {
                break;
            }
            barrier |= o.kind == LITRYN_LINEBREAK_MANDATORY;
            ++opportunity;
        }
        while (scalar < b->text.scalar_count &&
               litryn_typesetting_scalar_at(&b->text, scalar).logical_start < c->logical_start)
        {
            ++scalar;
        }
        const litryn_typesetting_scalar a_value =
            scalar < b->text.scalar_count ? litryn_typesetting_scalar_at(&b->text, scalar)
                                          : (litryn_typesetting_scalar){0};
        const litryn_typesetting_scalar *a = scalar < b->text.scalar_count ? &a_value : NULL;
        tracking_point v = {.bad_before = bad, .negative_glyphs_before = negative_glyphs};
        /* Its outermost glyphs, which a face's own margin data is read by: a cluster's glyphs are
         * in one piece. */
        litryn_u32 left_glyph = UINT32_MAX;
        litryn_u32 right_glyph = UINT32_MAX;
        if (b->request->fitting && c->glyph_count)
        {
            const litryn_typesetting_glyph *glyphs =
                litryn_typesetting_glyphs(&b->text, c->first_glyph);
            for (size_t g = 0; g < c->glyph_count; ++g)
            {
                ++b->report.interactive.fitting_glyph_visits;
                negative_glyphs += glyphs[g].x_advance < 0;
            }
            if (b->options.fitting_glyphs)
            {
                left_glyph = glyphs[0].glyph;
                right_glyph = glyphs[c->glyph_count - 1].glyph;
            }
        }
        v.negative_glyphs_after = negative_glyphs;
        v.identity = a && a->logical_start == c->logical_start &&
                     a->logical_length == c->logical_length && c->logical_length &&
                     a->level == r->record->level;
        b->report.interactive.tracking_cluster_queries += b->request->tracking_policy != NULL;
        b->report.interactive.fitting_index_clusters += b->request->fitting != NULL;
        if (v.identity)
        {
            litryn_shaped_cluster geometry = {
                .display_utf8 =
                    litryn_text_bytes_at(&text, &held, c->logical_start, c->logical_length),
                .display_length = c->logical_length,
                .logical_start = c->logical_start,
                .logical_length = c->logical_length,
                .affinity = LITRYN_LINE_COMPOSE_BEFORE,
                .level = r->record->level,
                .direction = r->record->direction,
                .left_glyph = left_glyph,
                .right_glyph = right_glyph};
            TRY(litryn_flow_visit_fragments(b->fast->flow, c->logical_start,
                                            c->logical_start + c->logical_length, tracking_geometry,
                                            &geometry.geometry));
            v.cluster = intrinsic_cluster(&geometry);
        }
        v.valid = v.identity && r->record->level == base &&
                  !(b->request->fitting && v.cluster.design_advance < 0);
        if (i && b->request->tracking_policy)
        {
            /* The paragraph's first cluster has no neighbour in it. */
            const tracking_point *prev = i > first ? &points[i - 1 - first] : NULL;
            const litryn_typesetting_cluster pc_value =
                litryn_typesetting_cluster_at(&b->text, i - 1);
            const litryn_typesetting_cluster *pc = &pc_value;
            bool adjacent =
                prev && !barrier &&
                litryn_typesetting_run_at(&b->text, pc->run).paragraph == r->paragraph &&
                pc->logical_start + pc->logical_length == c->logical_start;
            litryn_tracking_intrinsic_certificate cert = {0};
            if (adjacent && v.valid && prev->valid)
            {
                ++b->report.interactive.tracking_intrinsic_original_calls;
                TRY(tracking_pair(b, r->paragraph, base & 1 ? v.cluster : prev->cluster,
                                  base & 1 ? prev->cluster : v.cluster, &cert));
                if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                {
                    return LITRYN_OK;
                }
            }
            uncertified += !cert.certified;
            TRY(tracking_total_add(&stretch,
                                   (tracking_total){.low = (litryn_u64)cert.capacity.stretch}));
            TRY(tracking_total_add(&shrink,
                                   (tracking_total){.low = (litryn_u64)cert.capacity.shrink}));
        }
        bad += !v.valid;
        v.bad_after = bad;
        v.uncertified = uncertified;
        v.stretch = stretch;
        v.shrink = shrink;
        points[i - first] = v;
    }
    return LITRYN_OK;
}

static bool same_original_space(const litryn_tracking_intrinsic_cluster *a,
                                const litryn_tracking_intrinsic_cluster *z)
{
#define SAME(field) (a->field == z->field)
    return SAME(logical_start) && SAME(logical_length) && SAME(affinity) && SAME(origin_mask) &&
           SAME(key.family.offset) && SAME(key.family.length) && SAME(key.language.offset) &&
           SAME(key.language.length) && litryn_typesetting_same_features(&a->key, &z->key) &&
           SAME(key.tracking.numerator) && SAME(key.tracking.denominator) &&
           SAME(key.tracking.negative) && litryn_typesetting_same_position(&a->key, &z->key) &&
           litryn_typesetting_same_transform(&a->key, &z->key) &&
           SAME(key.size.absolute.numerator) && SAME(key.size.absolute.denominator) &&
           SAME(key.size.absolute.negative) && SAME(key.size.em.numerator) &&
           SAME(key.size.em.denominator) && SAME(key.size.em.negative) && SAME(key.weight) &&
           SAME(key.width) && SAME(key.style) && SAME(face.value) && SAME(script.tag[0]) &&
           SAME(script.tag[1]) && SAME(script.tag[2]) && SAME(script.tag[3]) &&
           SAME(shaping_direction) && SAME(final_direction) && SAME(final_level) &&
           SAME(units_per_em) && SAME(design_advance);
#undef SAME
}

/* Patch spaces borrow a certificate only after proving the entire ordinary
 * request equals that original space. Generated/mixed/changed spaces stay exact. */
static litryn_result patch_spaces(builder *b, const litryn_compose_cluster_view *v,
                                  bool reconstructed, bool incoming, tracking_side *out)
{
    out->spacing_valid = v->valid;
    for (size_t i = 0; i < v->count; ++i)
    {
        const litryn_shaped_cluster *c = &v->clusters[i];
        ++b->report.interactive.patch_space_visits;
        bool has_space = false;
        for (size_t byte = 0; byte < c->display_length && !has_space; ++byte)
        {
            ++b->report.interactive.patch_space_byte_visits;
            has_space = c->display_utf8[byte] == ' ';
        }
        if (!has_space)
        {
            continue;
        }
        if (reconstructed)
        {
            /* Only a wholly proved ordinary suppressed suffix is admitted here.
             * Actual shaped metrics enter a separately opted-in certificate. */
            if (i < v->count - v->suppressed_count || c->display_length != 1 ||
                c->logical_length != 1 || !b->options.reconstructed_spacing_intrinsic)
            {
                out->spacing_valid = false;
                continue;
            }
            litryn_spacing_intrinsic_request q = {.linebreak = b->request->linebreak,
                                                  .space = LITRYN_SPACING_ORDINARY_SPACE,
                                                  .origin = LITRYN_LINE_DISCRETIONARY_ORIGINAL,
                                                  .logical_start = c->logical_start,
                                                  .logical_length = c->logical_length,
                                                  .affinity =
                                                      (litryn_line_compose_affinity)c->affinity,
                                                  .key = c->geometry.key,
                                                  .face = c->geometry.face,
                                                  .script = c->geometry.script,
                                                  .level = c->level,
                                                  .direction = c->direction,
                                                  .design_advance = c->geometry.design_advance,
                                                  .units_per_em = c->geometry.units_per_em};
            litryn_spacing_intrinsic_certificate cert = {0};
            ++b->report.interactive.reconstruction_spacing_calls;
            TRY(b->options.reconstructed_spacing_intrinsic(
                b->options.reconstructed_spacing_intrinsic_user, &q, &cert));
            if (!litryn_spacing_capacity_valid(cert.capacity) ||
                (!cert.unsuppressed_valid &&
                 (cert.capacity.adjustable || cert.capacity.stretch || cert.capacity.shrink)))
            {
                b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
                return LITRYN_OK;
            }
            out->spacing_valid &= cert.suppressed_valid;
            continue;
        }
        /* No original space ends a LEFT patch whose summary is read: its replacement ends it
         * (validate_transform puts it at the boundary), generated, never ORIGINAL; an empty one
         * is `empty` and its lines are composed exactly. Every original space it holds has the
         * replacement after it on its line, as an incoming (RIGHT) patch's last space has its
         * line's kept text, which the edge proves (litryn_optimizer_prefix_facts). */
        const bool last = i == (c->level & 1 ? 0 : v->count - 1);
        if (c->display_length != 1 || c->logical_length != 1 ||
            c->geometry.origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL)
        {
            out->spacing_valid = false;
            continue;
        }
        size_t index = litryn_flow_cluster_lower(b->fast->flow, c->logical_start);
        litryn_tracking_intrinsic_cluster actual = intrinsic_cluster(c);
        const tracking_point *original = TRACKING_AT(b, index);
        const space_point *space = SPACE_AT(b, index);
        if (!original || !space || !original->identity ||
            !same_original_space(&actual, &original->cluster) ||
            space->unsuppressed_before != space->unsuppressed_after)
        {
            out->spacing_valid = false;
            continue;
        }
        TRY(add(out->space_stretch, space->capacity.stretch, &out->space_stretch));
        TRY(add(out->space_shrink, space->capacity.shrink, &out->space_shrink));
        b->report.interactive.incoming_end_spaces += last && incoming;
    }
    return LITRYN_OK;
}

static bool prepared_spacing(builder *b, const litryn_compose_prepared_boundary *p,
                             litryn_layout_unit *stretch, litryn_layout_unit *shrink)
{
    litryn_compose_cluster_view v = {0};
    litryn_compose_prepared_clusters(p, &v);
    if (!v.clusters || v.cache_index >= b->fast->tracking_sides.length)
    {
        return false;
    }
    const tracking_side *s = &((const tracking_side *)b->fast->tracking_sides.data)[v.cache_index];
    *stretch = s->space_stretch;
    *shrink = s->space_shrink;
    return s->spacing_valid;
}

litryn_result litryn_optimizer_tracking_prepare(builder *b, litryn_compose_prepared_boundary *p)
{
    litryn_compose_prepared_facts facts;
    litryn_compose_prepared_get(p, &facts);
    TRY(litryn_compose_prepared_index_clusters(p, b->fast->tracking_sides.length));
    litryn_compose_prefix *prefix = NULL;
    TRY(litryn_compose_prepared_prefix(p, &prefix));
    for (size_t side = 0; side < 2; ++side)
    {
        litryn_compose_cluster_view v = {0};
        if (!side)
        {
            litryn_compose_prepared_clusters(p, &v);
        }
        else if (prefix)
        {
            litryn_compose_prefix_clusters(prefix, &v);
        }
        b->report.interactive.tracking_cluster_queries += b->request->tracking_policy ? v.count : 0;
        b->report.interactive.fitting_patch_clusters += b->request->fitting ? v.count : 0;
        size_t kept = v.count - v.suppressed_count;
        tracking_side s = {.valid = v.valid, .count = kept};
        if (kept)
        {
            s.first = intrinsic_cluster(&v.clusters[0]);
            s.last = intrinsic_cluster(&v.clusters[kept - 1]);
        }
        if (b->request->fitting)
        {
            b->report.interactive.fitting_glyph_visits += v.glyph_count;
            s.valid &= v.nonbacktracking;
            for (size_t i = 0; i < v.count; ++i)
            {
                s.valid &= v.clusters[i].geometry.design_advance >= 0;
            }
        }
        litryn_result status = patch_spaces(b, &v, facts.reconstruction && !side, side, &s);
        if (status == LITRYN_OK && b->request->desired)
        {
            status = piece_desired(b, &v, &s);
        }
        /* A piece embedded at another level than its paragraph's (text against its direction)
         * lends only its spaces: the joins of tracking, fitting and desired spacing assume its
         * clusters run in the paragraph's direction. */
        const unsigned char base =
            litryn_typesetting_paragraph_at(&b->text, facts.candidate.paragraph).base_level;
        for (size_t i = 0; i < v.count; ++i)
        {
            if (v.clusters[i].level != base)
            {
                s.valid = s.desired_valid = false;
            }
        }
        for (size_t i = 1;
             b->request->tracking_policy && v.valid && i < kept && status == LITRYN_OK; ++i)
        {
            litryn_tracking_intrinsic_certificate cert;
            ++b->report.interactive.tracking_intrinsic_patch_calls;
            status = tracking_pair(b, b->report.paragraph, intrinsic_cluster(&v.clusters[i - 1]),
                                   intrinsic_cluster(&v.clusters[i]), &cert);
            if (status != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                litryn_compose_prefix_destroy(prefix);
                return status;
            }
            s.valid &= cert.certified;
            if (status == LITRYN_OK)
            {
                status = tracking_total_add(
                    &s.stretch, (tracking_total){.low = (litryn_u64)cert.capacity.stretch});
            }
            if (status == LITRYN_OK)
            {
                status = tracking_total_add(
                    &s.shrink, (tracking_total){.low = (litryn_u64)cert.capacity.shrink});
            }
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_push(&b->fast->tracking_sides, &s, sizeof(s));
        }
        if (status != LITRYN_OK)
        {
            litryn_compose_prefix_destroy(prefix);
            return status;
        }
    }
    litryn_compose_prefix_destroy(prefix);
    return LITRYN_OK;
}

/* A line that takes the spacing ranges: a soft line, or a last or forced one its paragraph
 * justifies too (`full-justify`; justification_internal.c's line_justified). */
static bool adjusted(const builder *b, const litryn_line_compose_line *line)
{
    return line->end == LITRYN_LINEFLOW_SOFT_WRAP ||
           (b->request->justify_last && !b->request->start_aligned && line->display_length);
}

/* At most three proved physical pieces; no heap allocation or candidate bidi. */
static litryn_result tracking_facts(builder *b, size_t start, size_t end,
                                    const litryn_compose_prefix *prefix,
                                    const litryn_compose_prepared_boundary *left, evaluated *out,
                                    bool *eligible)
{
    *eligible = true;
    if (!b->request->tracking_policy || !adjusted(b, &out->lines[0]))
    {
        return LITRYN_OK;
    }
    tracking_side parts[3] = {0};
    if (prefix || left)
    {
        litryn_compose_cluster_view v;
        const tracking_side *s = b->fast->tracking_sides.data;
        if (prefix)
        {
            litryn_compose_prefix_clusters(prefix, &v);
            if (!v.count || !v.clusters || v.cache_index >= b->fast->tracking_sides.length)
            {
                *eligible = false;
                return LITRYN_OK;
            }
            parts[0] = s[v.cache_index];
        }
        if (left)
        {
            litryn_compose_prepared_clusters(left, &v);
            if (!v.count || !v.clusters || v.cache_index >= b->fast->tracking_sides.length)
            {
                *eligible = false;
                return LITRYN_OK;
            }
            parts[2] = s[v.cache_index];
        }
        b->report.interactive.tracking_patch_internal_queries +=
            (size_t)(prefix != NULL) + (size_t)(left != NULL);
    }
    ++b->report.interactive.tracking_original_range_queries;
    size_t first = litryn_flow_cluster_lower(b->fast->flow, start);
    size_t last = litryn_flow_cluster_lower(b->fast->flow, end);
    bool rtl = litryn_typesetting_paragraph_at(&b->text, out->lines[0].paragraph).base_level & 1;
    if (first < last)
    {
        const tracking_point *pl = TRACKING_AT(b, last - 1);
        const tracking_point *pf = TRACKING_AT(b, first);
        if (!pl || !pf)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Its paragraph searched, so it is kept. */
        }
        parts[1] = (tracking_side){.count = last - first,
                                   .valid = pl->bad_after == pf->bad_before &&
                                            pl->uncertified == pf->uncertified,
                                   .first = (rtl ? pl : pf)->cluster,
                                   .last = (rtl ? pf : pl)->cluster};
        TRY(tracking_total_difference(pl->stretch, pf->stretch, &parts[1].stretch));
        TRY(tracking_total_difference(pl->shrink, pf->shrink, &parts[1].shrink));
    }
    tracking_total stretch = {0};
    tracking_total shrink = {0};
    tracking_side *previous = NULL;
    for (size_t i = 0; i < 3; ++i)
    {
        tracking_side *s = &parts[rtl ? 2 - i : i];
        if (!s->count)
        {
            continue;
        }
        if (!s->valid)
        {
            *eligible = false;
            break;
        }
        TRY(tracking_total_add(&stretch, s->stretch));
        TRY(tracking_total_add(&shrink, s->shrink));
        if (previous)
        {
            litryn_tracking_intrinsic_certificate cert;
            ++b->report.interactive.tracking_intrinsic_cross_calls;
            ++b->report.interactive.tracking_cross_pair_queries;
            TRY(tracking_pair(b, b->report.paragraph, previous->last, s->first, &cert));
            if (!cert.certified)
            {
                *eligible = false;
                break;
            }
            TRY(tracking_total_add(&stretch,
                                   (tracking_total){.low = (litryn_u64)cert.capacity.stretch}));
            TRY(tracking_total_add(&shrink,
                                   (tracking_total){.low = (litryn_u64)cert.capacity.shrink}));
        }
        previous = s;
    }
    if (*eligible)
    {
        TRY(tracking_total_narrow(stretch, &out->tracking[0].stretch));
        TRY(tracking_total_narrow(shrink, &out->tracking[0].shrink));
    }
    b->report.interactive.tracking_fast_edges += *eligible;
    return LITRYN_OK;
}

static litryn_result fitting_facts(builder *b, size_t start, size_t end, size_t composed_end,
                                   const litryn_compose_prefix *prefix,
                                   const litryn_compose_prepared_boundary *left, evaluated *out,
                                   bool *eligible)
{
    if (!b->request->fitting || !*eligible)
    {
        return LITRYN_OK;
    }
    ++b->report.interactive.fitting_queries;
    tracking_side parts[3] = {0};
    const tracking_side *sides = b->fast->tracking_sides.data;
    litryn_compose_cluster_view v = {0};
    if (prefix)
    {
        litryn_compose_prefix_clusters(prefix, &v);
        if (v.cache_index >= b->fast->tracking_sides.length)
        {
            *eligible = false;
        }
        else
        {
            parts[0] = sides[v.cache_index];
        }
    }
    if (left)
    {
        litryn_compose_prepared_clusters(left, &v);
        if (v.cache_index >= b->fast->tracking_sides.length)
        {
            *eligible = false;
        }
        else
        {
            parts[2] = sides[v.cache_index];
        }
    }
    size_t first = litryn_flow_cluster_lower(b->fast->flow, start);
    size_t last = litryn_flow_cluster_lower(b->fast->flow, end);
    /* Ordinary fitting scans all composed runs, including the suppressed suffix.
     * Physical edge selection still uses only the retained range below. */
    size_t glyph_last = litryn_flow_cluster_lower(b->fast->flow, composed_end);
    if (first < glyph_last)
    {
        const tracking_point *pl = TRACKING_AT(b, glyph_last - 1);
        const tracking_point *pf = TRACKING_AT(b, first);
        if (!pl || !pf)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Its paragraph searched, so it is kept. */
        }
        if (pl->negative_glyphs_after != pf->negative_glyphs_before)
        {
            *eligible = false;
        }
    }
    bool rtl = litryn_typesetting_paragraph_at(&b->text, out->lines[0].paragraph).base_level & 1;
    if (first < last)
    {
        const tracking_point *pl = TRACKING_AT(b, last - 1);
        const tracking_point *pf = TRACKING_AT(b, first);
        if (!pl || !pf)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        parts[1] = (tracking_side){.count = last - first,
                                   .valid = pl->bad_after == pf->bad_before,
                                   .first = (rtl ? pl : pf)->cluster,
                                   .last = (rtl ? pf : pl)->cluster};
    }
    litryn_fitting_intrinsic_request q = {
        .paragraph = out->lines[0].paragraph, .linebreak = b->request->linebreak, .empty = true};
    for (size_t i = 0; i < 3; ++i)
    {
        const tracking_side *part = &parts[rtl ? 2 - i : i];
        if (!part->count)
        {
            continue;
        }
        *eligible &= part->valid;
        if (q.empty)
        {
            q.left = part->first;
            q.empty = false;
        }
        q.right = part->last;
    }
    if (!*eligible)
    {
        ++b->report.interactive.fitting_fallbacks;
        return LITRYN_OK;
    }
    litryn_fitting_intrinsic_certificate cert = {0};
    b->report.interactive.fitting_byte_visits += q.left.display_length + q.right.display_length;
    TRY(b->options.fitting_intrinsic(b->options.fitting_intrinsic_user, &q, &cert));
    /* Width retirement's exchange holds only while no allowance passes its edge cluster's
     * advance (retirement_applies). */
    if (cert.allowance.left < 0 || cert.allowance.right < 0 ||
        cert.allowance.placement > LITRYN_OPTICAL_FITTING_END ||
        cert.allowance.left > INT64_MAX - cert.allowance.right ||
        (!cert.certified &&
         (cert.allowance.left || cert.allowance.right || cert.allowance.justify)) ||
        (!q.empty && (cert.allowance.left > q.left.natural_advance ||
                      cert.allowance.right > q.right.natural_advance)))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        *eligible = false;
        return LITRYN_OK;
    }
    *eligible = cert.certified;
    if (!*eligible)
    {
        ++b->report.interactive.fitting_fallbacks;
        return LITRYN_OK;
    }
    ++b->report.interactive.fitting_certified;
    litryn_justification_line *f = &out->facts[0];
    f->optically_fitted = true;
    f->optical_left = cert.allowance.left;
    f->optical_right = cert.allowance.right;
    f->optical_justify = !b->request->start_aligned && cert.allowance.justify &&
                         out->lines[0].display_length != 0 && adjusted(b, &out->lines[0]);
    litryn_layout_unit extra = litryn_optical_fitting_unjustified(&cert.allowance, rtl);
    if (f->optical_justify)
    {
        TRY(add(cert.allowance.left, cert.allowance.right, &extra));
    }
    TRY(add(f->target_advance, extra, &f->target_advance));
    return LITRYN_OK;
}

static bool expansion_indexed(const builder *b)
{
    return b->request->expansion_policy && b->options.expansion_intrinsic;
}

/* One paragraph's runs [first, end). */
static litryn_result expansion_index(builder *b, size_t first, size_t end)
{
    if (!expansion_indexed(b))
    {
        return LITRYN_OK;
    }
    litryn_font_expansion_intrinsic_certificate *certificates = b->fast->expansion.data;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, i);
        const litryn_typesetting_run_view *r = &r_at;
        if (r->record->object)
        {
            /* A fixed box (LANGUAGE §5): ordinary analysis asks no policy and gives it none. */
            certificates[i] = (litryn_font_expansion_intrinsic_certificate){.certified = true};
            continue;
        }
        litryn_font_expansion_intrinsic_request q = {.paragraph = r->paragraph,
                                                     .linebreak = b->request->linebreak,
                                                     .key = r->record->key,
                                                     .face = r->record->face,
                                                     .script = r->record->script,
                                                     .shaping_direction = r->record->direction,
                                                     .units_per_em = r->record->units_per_em,
                                                     .origin_mask = LITRYN_FONT_EXPANSION_ORIGINAL};
        litryn_font_expansion_intrinsic_certificate c = {0};
        ++b->report.interactive.expansion_intrinsic_calls;
        TRY(b->options.expansion_intrinsic(b->options.expansion_intrinsic_user, &q, &c));
        if (!litryn_expansion_limit_valid(c.limit) ||
            (!c.certified && (c.limit.adjustable || c.limit.stretch_ppm || c.limit.shrink_ppm)))
        {
            b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
            return LITRYN_OK;
        }
        certificates[i] = c;
    }
    return LITRYN_OK;
}

typedef struct expansion_query
{
    builder *b;
    litryn_paragraph_expansion_line *line;
    bool valid;
} expansion_query;

static litryn_result expansion_fragment(void *user, const litryn_shaped_fragment *f, size_t run)
{
    expansion_query *q = user;
    builder *b = q->b;
    if (!q->valid)
    {
        return LITRYN_OK;
    }
    ++b->report.interactive.expansion_fragment_queries;
    b->report.interactive.expansion_patch_queries += run == SIZE_MAX;
    litryn_layout_unit stretch;
    litryn_layout_unit shrink;
    const litryn_font_expansion_intrinsic_certificate *certificates = b->fast->expansion.data;
    if (run < b->fast->expansion.length && certificates[run].certified)
    {
        TRY(litryn_expansion_capacity(f->base_advance, certificates[run].limit, &stretch, &shrink));
    }
    else
    {
        litryn_font_expansion_policy_request request = {.paragraph = b->report.paragraph,
                                                        .linebreak = b->request->linebreak,
                                                        .key = f->key,
                                                        .face = f->face,
                                                        .script = f->script,
                                                        .shaping_direction = f->shaping_direction,
                                                        .units_per_em = f->units_per_em,
                                                        .origin_mask = f->origin_mask,
                                                        .design_advance = f->design_advance,
                                                        .base_advance = f->base_advance};
        litryn_font_expansion_opportunity o = {0};
        ++b->report.interactive.expansion_policy_calls;
        TRY(litryn_expansion_analyze_fragment(&request, b->request->expansion_policy,
                                              b->request->expansion_user, &o, &q->valid));
        if (!q->valid)
        {
            return LITRYN_OK;
        }
        stretch = o.stretch;
        shrink = o.shrink;
    }
    TRY(add(q->line->stretch, stretch, &q->line->stretch));
    TRY(add(q->line->shrink, shrink, &q->line->shrink));
    return LITRYN_OK;
}

/* A line's measurement groups in order (PARAGRAPH_OPTIMIZATION "Measurement groups"): each
 * fragment is held until the next, which joins it where both name one original run. A fragment
 * standing alone keeps its run's certificate; one joined asks the policy. */
typedef struct expansion_groups
{
    expansion_query *q;
    litryn_shaped_fragment held;
    size_t join, certificate;
    bool holding, joined;
} expansion_groups;

static litryn_result groups_flush(expansion_groups *g)
{
    if (!g->holding)
    {
        return LITRYN_OK;
    }
    g->holding = false;
    return expansion_fragment(g->q, &g->held, g->joined ? SIZE_MAX : g->certificate);
}

static litryn_result groups_add(expansion_groups *g, const litryn_shaped_fragment *f, size_t join,
                                size_t certificate)
{
    if (g->holding && join != SIZE_MAX && g->join == join)
    {
        litryn_shaped_fragment *h = &g->held;
        int64_t design = f->design_advance;
        if ((design > 0 && h->design_advance > INT64_MAX - design) ||
            (design < 0 && h->design_advance < INT64_MIN - design))
        {
            return LITRYN_ERROR_LIMIT;
        }
        h->design_advance += design;
        h->origin_mask |= f->origin_mask;
        litryn_layout_unit size;
        litryn_layout_unit scaled;
        TRY(litryn_layout_from_length(h->key.size, &size));
        TRY(litryn_layout_scale_advance(h->design_advance, size, h->units_per_em, &scaled));
        if (scaled == INT64_MIN)
        {
            return LITRYN_ERROR_LIMIT;
        }
        h->base_advance = scaled < 0 ? -scaled : scaled;
        g->joined = true;
        return LITRYN_OK;
    }
    TRY(groups_flush(g));
    g->held = *f;
    g->join = join;
    g->certificate = certificate;
    g->holding = true;
    g->joined = false;
    return LITRYN_OK;
}

static litryn_result groups_original(void *user, const litryn_shaped_fragment *f, size_t run)
{
    expansion_groups *g = user;
    const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&g->q->b->text, run);
    const litryn_typesetting_run_view *r = &r_at;
    const bool joinable = !r->record->object && !r->record->tab_space && !r->record->drop_cap;
    return groups_add(g, f, joinable ? run : SIZE_MAX, run);
}

/* [from, start): original text a proved-original prefix stands for, its last group joined as
 * `before` names; [start, end): the line's original text; prefix and left: patches before and
 * after it, their groups beside that text joined as `before` and `after` name. */
static litryn_result expansion_facts(builder *b, size_t from, size_t start, size_t end,
                                     const litryn_compose_prefix *prefix,
                                     const litryn_flow_join *before,
                                     const litryn_compose_prepared_boundary *left,
                                     const litryn_flow_join *after, evaluated *out)
{
    out->expansion_range = (litryn_optimizer_range){.start = from, .end = end};
    if (!b->request->expansion_policy || !adjusted(b, &out->lines[0]))
    {
        return LITRYN_OK;
    }
    expansion_query q = {.b = b, .line = &out->expansion[0], .valid = true};
    const size_t before_run = before ? before->run : SIZE_MAX;
    const litryn_shaped_fragment *fragments;
    size_t count;
    if (from == start && before_run == SIZE_MAX && (!after || after->run == SIZE_MAX))
    {
        /* No group joins a patch: each fragment is its own. */
        if (prefix)
        {
            litryn_compose_prefix_fragments(prefix, &fragments, &count);
            for (size_t i = 0; i < count; ++i)
            {
                TRY(expansion_fragment(&q, &fragments[i], SIZE_MAX));
            }
        }
        TRY(litryn_flow_visit_fragments(b->fast->flow, start, end, expansion_fragment, &q));
        if (left)
        {
            litryn_compose_prepared_fragments(left, &fragments, &count);
            for (size_t i = 0; i < count; ++i)
            {
                TRY(expansion_fragment(&q, &fragments[i], SIZE_MAX));
            }
        }
        out->usable = q.valid;
        return LITRYN_OK;
    }
    expansion_groups g = {.q = &q};
    if (from < start)
    {
        TRY(litryn_flow_visit_fragments(b->fast->flow, from, start, groups_original, &g));
        g.join = g.holding ? before_run : SIZE_MAX;
    }
    if (prefix)
    {
        litryn_compose_prefix_fragments(prefix, &fragments, &count);
        for (size_t i = 0; i < count; ++i)
        {
            TRY(groups_add(&g, &fragments[i], SIZE_MAX, SIZE_MAX));
        }
        g.join = g.holding ? before_run : SIZE_MAX;
    }
    TRY(litryn_flow_visit_fragments(b->fast->flow, start, end, groups_original, &g));
    if (left)
    {
        litryn_compose_prepared_fragments(left, &fragments, &count);
        for (size_t i = 0; i < count; ++i)
        {
            TRY(groups_add(&g, &fragments[i], !i && after ? after->run : SIZE_MAX, SIZE_MAX));
            g.join = SIZE_MAX; /* A patch's later groups are its own. */
        }
    }
    TRY(groups_flush(&g));
    out->usable = q.valid;
    return LITRYN_OK;
}

/* Lines placed through the index by certified vertical metrics: unequal measures, a drop cap or
 * forced first line (indexed_flow), or a paragraph composed line by line (line_flow), whose lines
 * are composed where the flow certifies nothing. */
static bool vertical_indexed(const builder *b)
{
    const litryn_paragraph_flow *f = b->request->flow;
    return f && (b->indexed_flow || (b->line_flow && f->region_count && f->vertical_intrinsic &&
                                     !b->options.complete_traversal));
}

static void vertical_join(litryn_paragraph_vertical *into, litryn_paragraph_vertical value)
{
    into->above = value.above > into->above ? value.above : into->above;
    into->below = value.below > into->below ? value.below : into->below;
    into->ascent = value.ascent > into->ascent ? value.ascent : into->ascent;
    into->leading = value.leading > into->leading ? value.leading : into->leading;
}

static void part_join(vertical_part *into, vertical_part value)
{
    vertical_join(&into->extents, value.extents);
    into->leads = into->leads || value.leads;
}

static bool vertical_equal(litryn_paragraph_vertical a, litryn_paragraph_vertical b)
{
    return a.above == b.above && a.below == b.below && a.ascent == b.ascent &&
           a.leading == b.leading;
}

/* Whether a callback's extents are a line's: none negative, their sum in range. */
static bool vertical_sound(litryn_paragraph_vertical v)
{
    return v.above >= 0 && v.below >= 0 && v.ascent >= 0 && v.ascent <= v.above && v.leading >= 0 &&
           v.above <= INT64_MAX - v.below;
}

static litryn_result vertical_certify(builder *b, size_t paragraph,
                                      const litryn_shaped_fragment *fragment,
                                      litryn_paragraph_vertical_certificate *out)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_vertical_intrinsic_request q = {
        .paragraph = paragraph, .linebreak = b->request->linebreak, .fragment = fragment};
    *out = (litryn_paragraph_vertical_certificate){0};
    ++b->report.interactive.vertical_certificate_calls;
    TRY(f->vertical_intrinsic(f->vertical_user, &q, out));
    if (!vertical_sound(out->vertical) || !vertical_sound(out->unled))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        out->certified = false;
    }
    return LITRYN_OK;
}

/* An inline object's run (LANGUAGE §5): its box, not its font, sets its extents, its height
 * above the baseline and maths' depth below it, as composition rounds them
 * (litryn_line_compose_run.object_ascent and object_descent). Lengths composition would refuse are
 * left uncertified, so such a line is composed and refused there. */
static litryn_result vertical_object(builder *b, const litryn_typesetting_run_view *r,
                                     const litryn_shaped_fragment *fragment,
                                     litryn_paragraph_vertical_certificate *out)
{
    *out = (litryn_paragraph_vertical_certificate){0};
    litryn_paragraph_vertical box = {0};
    if (((!r->record->math && !r->record->object_margin) ||
         r->record->object_height.absolute.numerator) &&
        litryn_layout_from_length(r->record->object_height, &box.above) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (r->record->math && r->record->object_depth.absolute.numerator &&
        litryn_layout_from_length(r->record->object_depth, &box.below) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (box.above < 0 || box.below < 0)
    {
        return LITRYN_OK;
    }
    box.ascent = box.above; /* Its content's own height above the baseline. */
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_vertical_intrinsic_request q = {.paragraph = r->paragraph,
                                                           .linebreak = b->request->linebreak,
                                                           .fragment = fragment,
                                                           .object = true,
                                                           .object_extents = box};
    ++b->report.interactive.vertical_certificate_calls;
    TRY(f->vertical_intrinsic(f->vertical_user, &q, out));
    if (!vertical_sound(out->vertical) || !vertical_sound(out->unled))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        out->certified = false;
    }
    return LITRYN_OK;
}

/* One certificate per shaped run. A paragraph whose runs all resolve to one value
 * answers a line in constant time; a mixed paragraph scans a line's runs. */
/* Paragraph p, whose runs are [first, end). */
static litryn_result vertical_index(builder *b, size_t p, size_t first, size_t end)
{
    {
        litryn_paragraph_vertical_certificate floor;
        TRY(vertical_certify(b, p, NULL, &floor));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        ((paragraph_vertical_facts *)b->fast->paragraph_vertical.data)[p] =
            (paragraph_vertical_facts){.floor = floor.vertical,
                                       .unled = floor.unled,
                                       .certified = floor.certified,
                                       .is_uniform = true};
    }
    paragraph_vertical_facts *paragraphs = b->fast->paragraph_vertical.data;
    vertical_part *runs = b->fast->run_vertical.data;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, i);
        const litryn_typesetting_run_view *r = &r_at;
        const litryn_shaped_fragment fragment = {.key = r->record->key,
                                                 .face = r->record->face,
                                                 .script = r->record->script,
                                                 .shaping_direction = r->record->direction,
                                                 .units_per_em = r->record->units_per_em,
                                                 .origin_mask = LITRYN_FONT_EXPANSION_ORIGINAL};
        litryn_paragraph_vertical_certificate c = {0};
        if (!r->record->object)
        {
            TRY(vertical_certify(b, r->paragraph, &fragment, &c));
        }
        else
        {
            TRY(vertical_object(b, r, &fragment, &c));
        }
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        runs[i] = (vertical_part){.extents = c.vertical, .leads = c.leads};
        paragraph_vertical_facts *facts = &paragraphs[r->paragraph];
        litryn_paragraph_vertical joined = facts->floor;
        vertical_join(&joined, c.vertical);
        if (!c.leads)
        {
            vertical_join(&joined, facts->unled);
        }
        facts->certified = facts->certified && c.certified;
        const bool opening = i == first;
        facts->is_uniform =
            facts->is_uniform && (opening || vertical_equal(joined, facts->uniform));
        facts->uniform = joined;
    }
    paragraph_vertical_facts *facts = &paragraphs[p];
    facts->run_first = first;
    facts->run_count = end - first;
    if (!facts->certified || facts->is_uniform || end - first < 2)
    {
        return LITRYN_OK;
    }
    const size_t n = end - first;
    size_t depth = 0;
    while (depth + 1 < sizeof(size_t) * 8 && ((size_t)2 << depth) <= n)
    {
        ++depth;
    }
    if (depth > SIZE_MAX / n || depth * n > SIZE_MAX / sizeof(vertical_part))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    vertical_part *levels = NULL;
    TRY(cluster_carve(&b->fast->blocks, &b->fast->block_at, &b->fast->block_used,
                      depth * n * sizeof(vertical_part), _Alignof(vertical_part),
                      (void **)&levels));
    for (size_t k = 1; k <= depth; ++k)
    {
        vertical_part *level = levels + (k - 1) * n;
        const vertical_part *below = k == 1 ? runs + first : levels + (k - 2) * n;
        const size_t half = (size_t)1 << (k - 1);
        for (size_t i = 0; i + 2 * half <= n; ++i)
        {
            level[i] = below[i];
            part_join(&level[i], below[i + half]);
        }
    }
    facts->levels = levels;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_certified_vertical(builder *b, const candidate *c, size_t start,
                                                  const litryn_compose_prefix *prefix,
                                                  evaluated *edge, bool *certified)
{
    *certified = false;
    if (c->line.paragraph >= b->fast->paragraph_vertical.length)
    {
        return LITRYN_OK; /* No vertical index: the line is composed. */
    }
    const paragraph_vertical_facts *facts =
        &((const paragraph_vertical_facts *)b->fast->paragraph_vertical.data)[c->line.paragraph];
    if (!facts->certified || edge->count != 1)
    {
        return LITRYN_OK;
    }
    vertical_part result = {.extents = facts->floor};
    size_t from = start;
    size_t to = c->line.visible_end;
    const litryn_compose_prepared_boundary *left = edge->usable ? edge->prepared : NULL;
    const litryn_compose_prefix *patches[2] = {prefix, NULL};
    litryn_compose_prepared_facts p;
    if (left)
    {
        litryn_compose_prepared_get(left, &p);
        to = p.left_start;
    }
    /* A prefix proved original has no patch fragments: its material is original runs. */
    const litryn_shaped_fragment *incoming_fragments = NULL;
    size_t incoming_count = 0;
    if (prefix)
    {
        litryn_compose_prefix_fragments(prefix, &incoming_fragments, &incoming_count);
    }
    if (incoming_count)
    {
        litryn_compose_prefix_facts incoming;
        litryn_compose_prefix_get_facts(prefix, &incoming);
        from = incoming.logical_end;
    }
    for (size_t side = 0; side < 2; ++side)
    {
        const litryn_shaped_fragment *fragments = NULL;
        size_t count = 0;
        if (!side && patches[0])
        {
            litryn_compose_prefix_fragments(patches[0], &fragments, &count);
        }
        else if (side && left)
        {
            litryn_compose_prepared_fragments(left, &fragments, &count);
        }
        for (size_t i = 0; i < count; ++i)
        {
            litryn_paragraph_vertical_certificate certificate;
            TRY(vertical_certify(b, c->line.paragraph, &fragments[i], &certificate));
            if (!certificate.certified || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
            part_join(&result, (vertical_part){certificate.vertical, certificate.leads});
        }
    }
    if (from < to)
    {
        if (facts->is_uniform)
        {
            /* Which has `unled` where its runs do not lead. */
            part_join(&result, (vertical_part){facts->uniform, true});
        }
        else
        {
            const size_t first = litryn_typesetting_cluster_at(
                                     &b->text, litryn_flow_cluster_lower(b->fast->flow, from))
                                     .run;
            const size_t last = litryn_typesetting_cluster_at(
                                    &b->text, litryn_flow_cluster_lower(b->fast->flow, to) - 1)
                                    .run;
            const vertical_part *runs = b->fast->run_vertical.data;
            if (first < facts->run_first || last < first ||
                last - facts->run_first >= facts->run_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A line's runs are its paragraph's. */
            }
            if (first == last)
            {
                part_join(&result, runs[first]);
            }
            else
            {
                /* Two overlapping powers of two cover the line's runs: the join is exact. */
                size_t k = 0;
                while (((size_t)2 << k) <= last - first + 1)
                {
                    ++k;
                }
                const vertical_part *level = facts->levels + (k - 1) * facts->run_count;
                part_join(&result, level[first - facts->run_first]);
                part_join(&result, level[last + 1 - ((size_t)1 << k) - facts->run_first]);
            }
        }
    }
    if (!result.leads)
    {
        vertical_join(&result.extents, facts->unled);
    }
    edge->certified_vertical = result.extents;
    *certified = true;
    return LITRYN_OK;
}

bool litryn_optimizer_fast_uniform_vertical(const builder *b, size_t paragraph)
{
    /* Unequal measures' (flow_retirement_applies); a uniform flow's lines composed one by one keep
     * the certificates for their own line search alone. */
    if (!b->fast || !b->indexed_flow || paragraph >= b->fast->paragraph_vertical.length)
    {
        return false;
    }
    const paragraph_vertical_facts *facts = b->fast->paragraph_vertical.data;
    return facts[paragraph].certified && facts[paragraph].is_uniform;
}

litryn_result litryn_optimizer_fast_create(builder *b)
{
    /* Uncertified fitting still uses the complete exact path. Unequal measures use
     * the index only with certified vertical metrics, as each line otherwise needs
     * a real composition for its callback; so do lines composed one by one in a flow.
     * Outside a flow those are composed exactly. */
    if (b->request->line_measure_count ||
        (b->request->flow && b->indexed_flow &&
         (!b->request->flow->region_count || !b->request->flow->vertical_intrinsic ||
          b->options.complete_traversal)) ||
        (b->request->line_oriented && !b->request->flow) ||
        (b->request->fitting && !b->options.fitting_intrinsic) ||
        (b->request->spacing_policy && !b->intrinsic) ||
        (b->request->tracking_policy && !b->options.tracking_intrinsic))
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(b->result->allocator, sizeof(*b->fast),
                        _Alignof(litryn_optimizer_fast_index), (void **)&b->fast));
    *b->fast = (litryn_optimizer_fast_index){0};
    TRY(litryn_vector_init(&b->fast->active, b->result->allocator, sizeof(active_group),
                           _Alignof(active_group)));
    TRY(litryn_vector_init(&b->fast->prepared, b->result->allocator,
                           sizeof(litryn_compose_prepared_boundary *),
                           _Alignof(litryn_compose_prepared_boundary *)));
    TRY(litryn_vector_init(&b->fast->expansion_selections, b->result->allocator,
                           sizeof(expansion_selection), _Alignof(expansion_selection)));
    TRY(litryn_vector_init(&b->fast->selected, b->result->allocator, sizeof(prepared_selection),
                           _Alignof(prepared_selection)));
    TRY(litryn_optimizer_resumption_init(&b->fast->resumption, b->result->allocator));
    TRY(litryn_vector_init(&b->fast->cold, b->result->allocator, sizeof(state), _Alignof(state)));
    TRY(litryn_vector_init(&b->fast->layout, b->result->allocator, sizeof(size_t),
                           _Alignof(size_t)));
    TRY(litryn_vector_init(&b->fast->dead_value, b->result->allocator, sizeof(litryn_layout_unit),
                           _Alignof(litryn_layout_unit)));
    TRY(litryn_vector_init(&b->fast->dead_least, b->result->allocator, sizeof(litryn_layout_unit),
                           _Alignof(litryn_layout_unit)));
    b->fast->dead_paragraph = SIZE_MAX;
    /* The evaluator already measured this input at this measure: one engine serves both. */
    b->fast->flow = litryn_compose_evaluator_flow(b->evaluator, b->request->max_inline_advance);
    b->fast->flow_borrowed = b->fast->flow != NULL;
    if (!b->fast->flow)
    {
        TRY(litryn_flow_create(b->result->allocator, b->request->linebreak,
                               b->request->max_inline_advance, &b->fast->flow));
    }
    TRY(litryn_flow_index_boundaries(b->fast->flow, &b->report.interactive.boundary_index_visits));
    TRY(litryn_flow_desired_index(b->fast->flow, b->request->desired, b->request->desired_user));
    const size_t paragraphs = b->text.paragraph_count;

    struct
    {
        litryn_vector *v;
        size_t count, width, align;
        bool wanted;
    } arrays[] = {{&b->fast->expansion, b->text.run_count,
                   sizeof(litryn_font_expansion_intrinsic_certificate),
                   _Alignof(litryn_font_expansion_intrinsic_certificate), expansion_indexed(b)},
                  {&b->fast->paragraph_vertical, paragraphs, sizeof(paragraph_vertical_facts),
                   _Alignof(paragraph_vertical_facts), vertical_indexed(b)},
                  {&b->fast->run_vertical, b->text.run_count, sizeof(vertical_part),
                   _Alignof(vertical_part), vertical_indexed(b)}};

    TRY(litryn_vector_init(&b->fast->space_runs, b->result->allocator, sizeof(cluster_run),
                           _Alignof(cluster_run)));
    TRY(litryn_vector_init(&b->fast->tracking_runs, b->result->allocator, sizeof(cluster_run),
                           _Alignof(cluster_run)));
    TRY(litryn_vector_init(&b->fast->blocks, b->result->allocator, sizeof(cluster_block),
                           _Alignof(cluster_block)));
    TRY(litryn_vector_init(&b->fast->spaces, b->result->allocator, sizeof(kept_space),
                           _Alignof(kept_space)));
    TRY(litryn_vector_init(&b->fast->kept, b->result->allocator,
                           sizeof(litryn_compose_prepared_boundary *),
                           _Alignof(litryn_compose_prepared_boundary *)));
    b->fast->points = SIZE_MAX;
    /* Sized for every paragraph or run; a paragraph's entries are written when it first
     * searches. */
    for (size_t i = 0; i < sizeof(arrays) / sizeof(arrays[0]); ++i)
    {
        if (!arrays[i].wanted)
        {
            continue;
        }
        TRY(litryn_vector_init(arrays[i].v, b->result->allocator, arrays[i].width,
                               arrays[i].align));
        TRY(litryn_vector_reserve_exact(arrays[i].v, arrays[i].count ? arrays[i].count : 1));
        arrays[i].v->length = arrays[i].count;
    }
    if (tracking_indexed(b))
    {
        TRY(litryn_vector_init(&b->fast->tracking_sides, b->result->allocator,
                               sizeof(tracking_side), _Alignof(tracking_side)));
    }
    return LITRYN_OK;
}

static bool same_spacing_certificate(const litryn_spacing_intrinsic_certificate *a,
                                     const litryn_spacing_intrinsic_certificate *z)
{
    return a->unsuppressed_valid == z->unsuppressed_valid &&
           a->suppressed_valid == z->suppressed_valid &&
           a->capacity.adjustable == z->capacity.adjustable &&
           a->capacity.stretch == z->capacity.stretch && a->capacity.shrink == z->capacity.shrink;
}

/* Space points of one paragraph's clusters [first, end): they restart at its first cluster. */
/* Whether the scalars from `first` exactly fill cluster c, each text at its paragraph's base
 * level: L1 then gives any of them the level it has, so no level boundary falls inside it on
 * any line. */
static bool uniform_cluster(const builder *b, size_t first, const litryn_typesetting_cluster *c)
{
    const unsigned char base = litryn_typesetting_paragraph_at(
                                   &b->text, litryn_typesetting_run_at(&b->text, c->run).paragraph)
                                   .base_level;
    const size_t end = (size_t)c->logical_start + c->logical_length;
    size_t at = c->logical_start;
    for (size_t i = first; i < b->text.scalar_count && at < end; ++i)
    {
        const litryn_typesetting_scalar s_value = litryn_typesetting_scalar_at(&b->text, i);
        const litryn_typesetting_scalar *s = &s_value;
        if (s->logical_start != at || s->level != base || s->kind != LITRYN_TEXT_ITEM_TEXT)
        {
            return false;
        }
        at += s->logical_length;
    }
    return at == end;
}

static litryn_result space_index(builder *b, size_t first, size_t end)
{
    if (first == end)
    {
        return LITRYN_OK;
    }
    size_t scalar = scalar_at(b, litryn_typesetting_cluster_at(&b->text, first).logical_start);
    size_t previous_paragraph = SIZE_MAX;
    size_t bad = 0;
    litryn_linebreak_paragraph opportunity_paragraph = {0};
    size_t opportunity = opportunity_after(
        b, litryn_typesetting_cluster_at(&b->text, first).logical_start, &opportunity_paragraph);
    int64_t stretch = 0;
    int64_t shrink = 0;
    size_t unsuppressed = 0;
    size_t suppressed = 0;
    space_point *points = NULL;
    TRY(cluster_entries(&b->fast->blocks, &b->fast->block_at, &b->fast->block_used,
                        &b->fast->space_runs, sizeof(space_point), _Alignof(space_point), first,
                        end, (void **)&points));
    /* Clusters, scalars and glyphs in order: each reader seeks a paragraph's piece once. */
    litryn_typesetting_reader clusters =
        litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_CLUSTERS);
    litryn_typesetting_reader scalars =
        litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_SCALARS);
    litryn_typesetting_reader glyphs = litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_GLYPHS);
    for (size_t i = first; i < end; ++i)
    {
        const litryn_typesetting_cluster c_value =
            litryn_typesetting_cluster_in(litryn_typesetting_reader_piece(&clusters, i), i);
        const litryn_typesetting_cluster *c = &c_value;
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, c->run);
        const litryn_typesetting_run_view *r = &r_at;
        bool barrier = r->paragraph != previous_paragraph;
        while (opportunity < b->breaks.opportunity_count)
        {
            const litryn_linebreak_opportunity o =
                litryn_linebreak_opportunity_at(&b->breaks, &opportunity_paragraph, opportunity);
            if (o.logical_boundary > c->logical_start)
            {
                break;
            }
            barrier |= o.kind == LITRYN_LINEBREAK_MANDATORY;
            ++opportunity;
        }
        if (barrier)
        {
            stretch = shrink = 0;
            bad = 0;
            unsuppressed = suppressed = 0;
        }
        while (
            scalar < b->text.scalar_count &&
            litryn_typesetting_scalar_in(litryn_typesetting_reader_piece(&scalars, scalar), scalar)
                    .logical_start < c->logical_start)
        {
            ++scalar;
        }
        const litryn_typesetting_scalar s_value =
            scalar < b->text.scalar_count
                ? litryn_typesetting_scalar_in(litryn_typesetting_reader_piece(&scalars, scalar),
                                               scalar)
                : (litryn_typesetting_scalar){0};
        const litryn_typesetting_scalar *s = scalar < b->text.scalar_count ? &s_value : NULL;
        /* Every possible L1/L2 boundary is a cluster boundary, without constructing a candidate
         * bidi line, where the cluster is one scalar or several of text at its paragraph's base
         * level (a ligature's letters, uniform_cluster). Other clusters use the exact
         * evaluator. */
        bool certified = s && s->logical_start == c->logical_start &&
                         (s->logical_length == c->logical_length || uniform_cluster(b, scalar, c));
        /* A tab's advance depends on where its line starts: a line holding one is composed. An
         * inline object (LANGUAGE §5) is indexed as its box: its advance the line index's unit
         * for it (lineflow), its height its run's vertical certificate (vertical_index). It is
         * no word space: its capacity is its maths glue's alone (below). */
        certified &= !(c->flags & LITRYN_TYPESETTING_CLUSTER_TAB);
        space_point p = {.stretch_before = stretch,
                         .shrink_before = shrink,
                         .bad_before = bad,
                         .unsuppressed_before = unsuppressed,
                         .suppressed_before = suppressed,
                         .suffix = c->logical_start,
                         .discarded = r->record->object && r->record->math_gap};
        if (certified && s->value == 0x20 && c->logical_length == 1)
        {
            litryn_spacing_space kind;
            TRY(litryn_spacing_original_kind(s, c->logical_start, c->logical_length, &kind));
            p.ordinary = kind == LITRYN_SPACING_ORDINARY_SPACE;
            if (p.ordinary && i > first && !barrier)
            {
                const space_point *previous = &points[i - 1 - first];
                const litryn_typesetting_cluster pc_value = litryn_typesetting_cluster_in(
                    litryn_typesetting_reader_piece(&clusters, i - 1), i - 1);
                const litryn_typesetting_cluster *pc = &pc_value;
                if (previous->ordinary &&
                    pc->logical_start + pc->logical_length == c->logical_start)
                {
                    p.suffix = previous->suffix;
                }
            }
            if (certified && b->request->spacing_policy)
            {
                int64_t design = 0;
                for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
                {
                    TRY(add(
                        design,
                        litryn_typesetting_glyph_in(litryn_typesetting_reader_piece(&glyphs, g), g)
                            .x_advance,
                        &design));
                }
                litryn_spacing_intrinsic_request q = {.linebreak = b->request->linebreak,
                                                      .space = kind,
                                                      .origin = LITRYN_LINE_DISCRETIONARY_ORIGINAL,
                                                      .logical_start = c->logical_start,
                                                      .logical_length = c->logical_length,
                                                      .affinity = LITRYN_LINE_COMPOSE_BEFORE,
                                                      .key = r->record->key,
                                                      .face = r->record->face,
                                                      .script = r->record->script,
                                                      .level = r->record->level,
                                                      .direction = r->record->direction,
                                                      .design_advance = design,
                                                      .units_per_em = r->record->units_per_em};
                ++b->report.interactive.intrinsic_calls;
                litryn_spacing_intrinsic_certificate certificate = {0};
                TRY(b->intrinsic(b->intrinsic_user, &q, &certificate));
                /* L1 resets whitespace ending a line to the paragraph's level, so a space embedded
                 * at another level (text against its paragraph's direction) stands at either:
                 * it is certified when its policy answers the same at both. */
                const unsigned char base =
                    litryn_typesetting_paragraph_at(&b->text, r->paragraph).base_level;
                if (r->record->level != base)
                {
                    litryn_spacing_intrinsic_request reset = q;
                    reset.level = base;
                    reset.direction = base & 1U ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
                    litryn_spacing_intrinsic_certificate at_base = {0};
                    ++b->report.interactive.intrinsic_calls;
                    TRY(b->intrinsic(b->intrinsic_user, &reset, &at_base));
                    certified = same_spacing_certificate(&certificate, &at_base);
                }
                p.capacity = certificate.capacity;
                if (!litryn_spacing_capacity_valid(p.capacity) ||
                    (!certificate.unsuppressed_valid &&
                     (p.capacity.adjustable || p.capacity.stretch || p.capacity.shrink)))
                {
                    b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
                    b->report.paragraph = r->paragraph;
                    b->report.boundary = c->logical_start;
                    return LITRYN_OK;
                }
                unsuppressed += !certificate.unsuppressed_valid;
                suppressed += p.ordinary && !certificate.suppressed_valid;
                b->report.interactive.unsuppressed_certificates += certificate.unsuppressed_valid;
                b->report.interactive.suppressed_certificates +=
                    p.ordinary && certificate.suppressed_valid;
            }
        }
        else if (certified && r->record->object && b->request->spacing_policy && c->glyph_count &&
                 (litryn_typesetting_glyph_at(&b->text, c->first_glyph + c->glyph_count - 1).flags &
                  LITRYN_TYPESETTING_GLYPH_MATH_GLUE))
        {
            /* A maths cluster holding stretchable spaces (litryn_math_glue): in a justified line
             * one opportunity of its own, TeX's capacity, as justification takes it (never the
             * spacing policy's); a discarded gap's goes with the line's suppressed suffix. */
            litryn_layout_unit size;
            TRY(litryn_layout_from_length(r->record->key.size, &size));
            TRY(litryn_math_glue_capacity(litryn_typesetting_glyphs(&b->text, c->first_glyph),
                                          c->glyph_count, size, r->record->units_per_em,
                                          &p.capacity.stretch, &p.capacity.shrink));
            p.capacity.adjustable = p.capacity.stretch || p.capacity.shrink;
        }
        TRY(add(stretch, p.capacity.stretch, &stretch));
        TRY(add(shrink, p.capacity.shrink, &shrink));
        bad += !certified;
        p.stretch_after = stretch;
        p.shrink_after = shrink;
        p.bad_after = bad;
        p.unsuppressed_after = unsuppressed;
        p.suppressed_after = suppressed;
        points[i - first] = p;
        previous_paragraph = r->paragraph;
    }
    return LITRYN_OK;
}

/* What the paragraph `points` names leaves when the next one starts to search: the capacities
 * of its space points, which the selected lines' check reads (replacing any of its clusters and
 * later ones an earlier search of it or of a later paragraph left), and the boundaries its
 * selected lines name; the boundaries it prepared otherwise are freed, and its points' storage
 * serves the next paragraph. */
static litryn_result points_release(builder *b)
{
    litryn_optimizer_fast_index *f = b->fast;
    if (f->points == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const cluster_run *runs = f->space_runs.data;
    if (f->space_runs.length)
    {
        const size_t first = runs[0].first;
        const kept_space *k = f->spaces.data;
        size_t lo = 0;
        size_t hi = f->spaces.length;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (k[mid].cluster < first)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        f->spaces.length = lo;
    }
    for (size_t r = 0; r < f->space_runs.length; ++r)
    {
        const space_point *points = runs[r].data;
        for (size_t i = runs[r].first; i < runs[r].end; ++i)
        {
            const litryn_spacing_capacity *c = &points[i - runs[r].first].capacity;
            if (c->adjustable || c->stretch || c->shrink)
            {
                const kept_space space = {i, *c};
                TRY(litryn_vector_append(&f->spaces, &space, 1));
            }
        }
    }
    litryn_compose_prepared_boundary **prepared = f->prepared.data;
    const prepared_selection *selected = f->selected.data;
    for (size_t s = f->selected_kept; s < f->selected.length; ++s)
    {
        for (size_t i = 0; i < f->prepared.length; ++i)
        {
            if (prepared[i] == selected[s].boundary)
            {
                TRY(litryn_vector_append(&f->kept, &prepared[i], 1));
                prepared[i] = prepared[--f->prepared.length];
                break;
            }
        }
    }
    f->selected_kept = f->selected.length;
    for (size_t i = 0; i < f->prepared.length; ++i)
    {
        litryn_compose_prepared_destroy(prepared[i]);
    }
    litryn_vector_clear(&f->prepared);
    litryn_vector_clear(&f->space_runs);
    litryn_vector_clear(&f->tracking_runs);
    f->space_cursor = 0;
    f->tracking_cursor = 0;
    f->block_at = 0;
    f->block_used = 0;
    f->points = SIZE_MAX;
    f->vertical = false;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_fast_paragraph(builder *b, size_t paragraph, bool vertical)
{
    if (!b->fast || paragraph >= b->text.paragraph_count)
    {
        return LITRYN_OK;
    }
    const bool indexed = b->fast->points == paragraph;
    vertical = vertical && vertical_indexed(b) && !(indexed && b->fast->vertical);
    if (indexed && !vertical)
    {
        return LITRYN_OK;
    }
    if (!indexed)
    {
        TRY(points_release(b));
        b->fast->points = paragraph;
    }
    const litryn_typesetting_paragraph shaped =
        litryn_typesetting_paragraph_at(&b->text, paragraph);
    const size_t lo = shaped.first_run;
    const size_t end = lo + shaped.run_count;
    size_t first_cluster = 0;
    size_t end_cluster = 0;
    if (lo < end)
    {
        const litryn_typesetting_run_view first = litryn_typesetting_run_at(&b->text, lo);
        const litryn_typesetting_run_view last =
            end == lo + 1 ? first : litryn_typesetting_run_at(&b->text, end - 1);
        first_cluster = first.first_cluster;
        end_cluster = last.first_cluster + last.record->cluster_count;
    }
    if (end_cluster > b->text.cluster_count || first_cluster > end_cluster)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!indexed)
    {
        TRY(space_index(b, first_cluster, end_cluster));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        TRY(expansion_index(b, lo, end));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    if (vertical)
    {
        TRY(vertical_index(b, paragraph, lo, end));
        b->fast->vertical = true;
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    return indexed ? LITRYN_OK : tracking_index(b, paragraph, first_cluster, end_cluster);
}

void litryn_optimizer_fast_destroy(builder *b)
{
    if (!b->fast)
    {
        return;
    }
    litryn_vector *lists[] = {&b->fast->prepared, &b->fast->kept};
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_compose_prepared_boundary **prepared = lists[k]->data;
        for (size_t i = 0; i < lists[k]->length; ++i)
        {
            litryn_compose_prepared_destroy(prepared[i]);
        }
        litryn_vector_destroy(lists[k]);
    }
    litryn_vector_destroy(&b->fast->spaces);
    litryn_vector_destroy(&b->fast->expansion_selections);
    litryn_vector_destroy(&b->fast->selected);
    litryn_vector_destroy(&b->fast->expansion);
    litryn_vector_destroy(&b->fast->tracking_runs);
    litryn_vector_destroy(&b->fast->space_runs);
    cluster_blocks_destroy(&b->fast->blocks);
    litryn_vector_destroy(&b->fast->tracking_sides);
    litryn_vector_destroy(&b->fast->run_vertical);
    litryn_vector_destroy(&b->fast->paragraph_vertical);
    if (!b->fast->flow_borrowed)
    {
        litryn_flow_destroy(b->fast->flow);
    }
    litryn_vector_destroy(&b->fast->active);
    litryn_optimizer_resumption_destroy(&b->fast->resumption);
    litryn_vector_destroy(&b->fast->cold);
    litryn_vector_destroy(&b->fast->layout);
    litryn_vector_destroy(&b->fast->dead_value);
    litryn_vector_destroy(&b->fast->dead_least);
    litryn_deallocate(b->result->allocator, b->fast, sizeof(*b->fast),
                      _Alignof(litryn_optimizer_fast_index));
    b->fast = NULL;
}

/* One compact fragment formula for safe, LEFT-prepared and RIGHT-prefix lines.
 * Only unchanged middle clusters enter the capacity/suffix index. Each original
 * run fragment keeps its exact rounding boundary; patch widths are already final. */
/* The fixed letter spacing (LANGUAGE §6) of a line's pieces: an incoming patch, the original
 * clusters [first, last), a patch ending the line; their widths lack it. */
typedef struct tracked_pieces
{
    const litryn_fixed_tracking_span *before, *after;
    /* A `before` piece proved original (its clusters the index's): where it starts. */
    bool original;
    size_t original_start;
    /* Otherwise each piece's desired spacing (piece_desired), NULL when it was not indexed. */
    const tracking_side *before_side, *after_side;
} tracked_pieces;

/* before and after (either NULL): the measurement groups of the patches beside [start, end), each
 * original run's slice measured once with them (litryn_flow_measure_joined). */
static litryn_result fragment_facts(builder *b, size_t start, size_t end, bool suppress,
                                    litryn_layout_unit prefix, litryn_layout_unit left,
                                    const litryn_flow_join *before, const litryn_flow_join *after,
                                    const litryn_flow_join *retained_after, bool incoming,
                                    const tracked_pieces *pieces, litryn_justification_line *f,
                                    bool *eligible, size_t *retained)
{
    *eligible = false;
    *f = (litryn_justification_line){.target_advance = b->search_measure};
    litryn_flow_engine *flow = b->fast->flow;
    size_t first = 0;
    size_t last = 0;
    if (start > end || !litryn_flow_cluster_find(flow, start, &first) ||
        !litryn_flow_cluster_find(flow, end, &last))
    {
        return LITRYN_OK;
    }
    /* Every index read below lies in [first, last), one searched paragraph's clusters. */
    const space_point *at_first = last > first ? SPACE_AT(b, first) : NULL;
    const space_point *at_last = last > first ? SPACE_AT(b, last - 1) : NULL;
    if (last > first && (!at_first || !at_last))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (last > first && at_last->bad_after != at_first->bad_before)
    {
        return LITRYN_OK;
    }
    size_t kept = last;
    size_t suffix = end;
    if (suppress && last > first && (at_last->ordinary || at_last->discarded))
    {
        suffix = at_last->suffix;
        if (suffix < start)
        {
            suffix = start;
        }
        kept = litryn_flow_cluster_lower(flow, suffix);
    }
    /* Independent state certificates: an uncertified suppressed space is still
     * eligible internally, and a suppressed-only certificate needs no capacity. */
    const space_point *at_kept_before = kept > first ? SPACE_AT(b, kept - 1) : NULL;
    const space_point *at_kept = last > kept ? SPACE_AT(b, kept) : NULL;
    if ((kept > first && !at_kept_before) || (last > kept && !at_kept))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (kept > first && at_kept_before->unsuppressed_after != at_first->unsuppressed_before)
    {
        ++b->report.interactive.uncertified_unsuppressed_edges;
        return LITRYN_OK;
    }
    if (last > kept && at_last->suppressed_after != at_kept->suppressed_before)
    {
        ++b->report.interactive.uncertified_suppressed_edges;
        return LITRYN_OK;
    }
    /* Desired spacing (LANGUAGE §6), which the index's widths lack: a line of original text,
     * also after a prefix proved original, adds it in constant time over the whole line; a line
     * with a reshaped piece is composed. A piece measured alone (no pieces) has none. */
    litryn_layout_unit desired = 0;
    if (pieces && litryn_flow_desired_any(flow))
    {
        size_t from = first;
        const tracking_side *sides[2] = {pieces->before && !pieces->original ? pieces->before_side
                                                                             : NULL,
                                         pieces->after ? pieces->after_side : NULL};
        if ((pieces->before && !pieces->original && (!sides[0] || !sides[0]->desired_valid)) ||
            (pieces->after && (!sides[1] || !sides[1]->desired_valid)) ||
            (pieces->before && pieces->original &&
             !litryn_flow_cluster_find(flow, pieces->original_start, &from)))
        {
            return LITRYN_OK;
        }
        TRY(litryn_flow_desired_sum(flow, from, kept, last, &desired));
        /* The line's pieces in order (a reshaped one before, the original text, one after): each
         * one's own, and a pair across each join of two. */
        const litryn_desired_class none = {0};
        litryn_desired_class firsts[3] = {none, none, none};
        litryn_desired_class lasts[3] = {none, none, none};
        bool present[3] = {sides[0] != NULL, from < last, sides[1] != NULL};
        for (size_t k = 0; k < 2; ++k)
        {
            if (sides[k])
            {
                TRY(add(desired, sides[k]->desired, &desired));
                firsts[2 * k] = sides[k]->desired_first;
                lasts[2 * k] = sides[k]->desired_last;
            }
        }
        if (present[1])
        {
            TRY(litryn_flow_desired_class(flow, from, &firsts[1]));
            TRY(litryn_flow_desired_class(flow, last - 1, &lasts[1]));
        }
        for (size_t k = 0, previous = SIZE_MAX; k < 3; ++k)
        {
            if (!present[k])
            {
                continue;
            }
            if (previous != SIZE_MAX)
            {
                litryn_layout_unit pair = 0;
                TRY(litryn_desired_pair(&lasts[previous], &firsts[k], &pair));
                TRY(add(desired, pair, &desired));
            }
            previous = k;
        }
    }
    ++b->report.interactive.range_queries;
    b->report.interactive.incoming_prefix_range_queries += incoming;
    if (kept != last && after && after->run != SIZE_MAX)
    {
        return LITRYN_OK; /* A suppressed suffix is never before a patch; composed exactly. */
    }
    TRY(litryn_flow_measure_joined(flow, start, first, end, last, before, after,
                                   &f->natural_advance));
    f->effective_natural_advance = f->natural_advance;
    if (kept == last && retained_after && after && retained_after->design != after->design)
    {
        /* The patch after it loses its suppressed spaces from the group it joins; the caller
         * takes them from the patch's own width (left_suppression). */
        TRY(litryn_flow_measure_joined(flow, start, first, end, last, before, retained_after,
                                       &f->effective_natural_advance));
    }
    if (kept != last)
    {
        ++b->report.interactive.range_queries;
        b->report.interactive.incoming_prefix_range_queries += incoming;
        TRY(litryn_flow_measure_joined(flow, start, first, suffix, kept, before, NULL,
                                       &f->effective_natural_advance));
    }
    /* Fixed letter spacing (LANGUAGE §6), which the index's and patches' widths lack: its line's
     * last tracked cluster takes none, and a suppressed space never has any. */
    if (pieces)
    {
        litryn_fixed_tracking_span middle;
        litryn_layout_unit tracked = 0;
        TRY(litryn_flow_tracking_span(flow, first, last, &middle));
        const litryn_fixed_tracking_span *line[] = {pieces->before, &middle, pieces->after};
        TRY(litryn_fixed_tracking_join(line, 3, &tracked));
        TRY(add(f->natural_advance, tracked, &f->natural_advance));
        TRY(litryn_flow_tracking_span(flow, first, kept, &middle));
        TRY(litryn_fixed_tracking_join(line, 3, &tracked));
        TRY(add(f->effective_natural_advance, tracked, &f->effective_natural_advance));
    }
    ++b->report.interactive.space_queries;
    b->report.interactive.incoming_prefix_space_queries += incoming;
    if (kept > first)
    {
        f->total_stretch = at_kept_before->stretch_after - at_first->stretch_before;
        f->total_shrink = at_kept_before->shrink_after - at_first->shrink_before;
    }
    TRY(add(f->natural_advance, desired, &f->natural_advance));
    TRY(add(f->effective_natural_advance, desired, &f->effective_natural_advance));
    TRY(add(f->natural_advance, prefix, &f->natural_advance));
    TRY(add(f->natural_advance, left, &f->natural_advance));
    TRY(add(f->effective_natural_advance, prefix, &f->effective_natural_advance));
    TRY(add(f->effective_natural_advance, left, &f->effective_natural_advance));
    *retained = suffix;
    *eligible = true;
    return LITRYN_OK;
}

static void fact_line(const builder *b, const candidate *c, size_t start, evaluated *out)
{
    out->count = 1;
    out->usable = out->fast = true;
    out->lines[0] = (litryn_line_compose_line){.paragraph = c->line.paragraph,
                                               .max_inline_advance = b->search_measure,
                                               .logical_start = start,
                                               .logical_length = c->line.visible_end - start,
                                               .display_length = c->line.visible_end - start,
                                               .consumed_boundary = c->line.consumed_boundary,
                                               .end = c->line.end};
}

litryn_result litryn_optimizer_fast_facts(builder *b, const candidate *c, size_t start,
                                          const litryn_compose_prefix *prefix, evaluated *out)
{
    if (prefix || c->authored || c->line.source != LITRYN_LINE_PLAN_BASE_OPPORTUNITY)
    {
        return LITRYN_OK;
    }
    const litryn_linebreak_opportunity o_value = litryn_optimizer_opportunity(b, c);
    const litryn_linebreak_opportunity *o = &o_value;
    if (o->safety != LITRYN_LINEBREAK_SHAPE_SAFE || (c->terminal && o->separator_length))
    {
        return LITRYN_OK;
    }
    /* Both callers clear out first: the facts are written in place, and an ineligible edge leaves
     * it cleared again, as if nothing had been written. */
    bool eligible;
    size_t retained = 0;
    const tracked_pieces whole = {0};
    TRY(fragment_facts(b, start, c->line.visible_end, c->line.end == LITRYN_LINEFLOW_SOFT_WRAP, 0,
                       0, NULL, NULL, NULL, false, &whole, &out->facts[0], &eligible, &retained));
    if (eligible)
    {
        fact_line(b, c, start, out);
        TRY(tracking_facts(b, start, retained, NULL, NULL, out, &eligible));
        TRY(fitting_facts(b, start, retained, c->line.visible_end, NULL, NULL, out, &eligible));
    }
    if (!eligible)
    {
        *out = (evaluated){0};
        return LITRYN_OK;
    }
    ++b->report.interactive.safe_queries;
    return expansion_facts(b, start, start, retained, NULL, NULL, NULL, NULL, out);
}

static litryn_result prepare_candidate(builder *b, candidate *c, size_t segment_start)
{
    c->preparation_checked = true;
    litryn_line_plan_line line = c->line;
    line.logical_start = segment_start;
    litryn_compose_preparation preparation;
    bool reconstructed = !c->authored && c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY;
    if (reconstructed)
    {
        TRY(litryn_compose_prepare_reconstruction(b->evaluator, &line, &preparation));
    }
    else
    {
        TRY(litryn_compose_prepare(b->evaluator, &line, b->options.discretionary_intrinsic,
                                   b->options.discretionary_intrinsic_user, &preparation));
    }
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    if (reconstructed)
    {
        ++w->reconstruction_preparations;
        w->reconstruction_resolver_calls += preparation.reconstruction_work.resolver_calls;
        w->reconstruction_shaper_calls += preparation.reconstruction_work.shaper_calls;
        w->reconstruction_cluster_visits += preparation.reconstruction_work.clusters_walked;
    }
    w->discretionary_certificate_calls += preparation.certificate_called;
    if (preparation.certificate_called)
    {
        w->discretionary_uncertified += preparation.certificate == LITRYN_DISCRETIONARY_UNCERTIFIED;
        w->discretionary_certified +=
            preparation.certificate == LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM;
        w->discretionary_certified_unavailable +=
            preparation.certificate == LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE;
    }
    w->prepared_boundaries += preparation.attempted;
    w->prepared_boundary_refusals += preparation.outcome != LITRYN_LINE_DISCRETIONARY_READY;
    w->prepared_boundary_retries += preparation.work.retries;
    if (preparation.boundary)
    {
        litryn_result status = litryn_vector_append(&b->fast->prepared, &preparation.boundary, 1);
        if (status != LITRYN_OK)
        {
            litryn_compose_prepared_destroy(preparation.boundary);
            return status;
        }
        c->prepared = preparation.boundary;
        litryn_compose_prepared_facts facts;
        litryn_compose_prepared_get(c->prepared, &facts);
        w->bounded_floor_certificates += facts.bounded_floor_valid;
        w->prepared_prefix_facts += !facts.unavailable;
        /* A LEFT patch that carries spaces borrows their original certificates
         * only through this proof; generated, changed or trailing spaces stay exact. */
        bool incoming_spacing = false;
        if (!facts.unavailable && !reconstructed)
        {
            litryn_compose_prefix *incoming = NULL;
            TRY(litryn_compose_prepared_prefix(c->prepared, &incoming));
            if (incoming)
            {
                litryn_compose_prefix_facts f;
                litryn_compose_prefix_get_facts(incoming, &f);
                incoming_spacing = f.spacing;
                litryn_compose_prefix_destroy(incoming);
            }
        }
        if ((reconstructed || b->request->tracking_policy || b->request->fitting ||
             b->request->desired || facts.spacing || incoming_spacing) &&
            !facts.unavailable)
        {
            TRY(litryn_optimizer_tracking_prepare(b, c->prepared));
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
        }
        /* Expansion and certified vertical metrics read patch fragment identities. */
        if ((b->request->expansion_policy || vertical_indexed(b)) && !facts.unavailable)
        {
            TRY(litryn_compose_prepared_measure(b->evaluator, c->prepared));
        }
    }
    return LITRYN_OK;
}

static litryn_result prepared_facts(builder *b, candidate *c, size_t start, size_t segment_start,
                                    const litryn_compose_prefix *prefix, evaluated *out)
{
    bool reconstructed =
        !c->authored && c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
        litryn_optimizer_opportunity(b, c).safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE &&
        b->options.reconstructed_spacing_intrinsic;
    if ((!reconstructed &&
         (!b->options.discretionary_intrinsic ||
          (!c->authored && c->line.source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION))) ||
        c->line.end != LITRYN_LINEFLOW_SOFT_WRAP)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    if (prefix)
    {
        ++w->prepared_fallback_prefix;
        return LITRYN_OK;
    }
    if (!c->preparation_checked)
    {
        TRY(prepare_candidate(b, c, segment_start));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    if (!c->prepared)
    {
        return LITRYN_OK;
    }
    litryn_compose_prepared_facts p;
    litryn_compose_prepared_get(c->prepared, &p);
    litryn_line_plan_line line = c->line;
    line.logical_start = start;
    litryn_compose_prepared_use use = {.has_left_splice_floor = true, .left_splice_floor = start};
    bool eligible;
    w->reconstruction_reuse_queries += p.reconstruction;
    TRY(litryn_compose_prepared_can_reuse(b->evaluator, c->prepared, &line, use, &eligible));
    if (!eligible)
    {
        ++w->prepared_fallback_start;
        return LITRYN_OK;
    }
    if (p.unavailable)
    {
        ++w->prepared_unavailable_edges;
        *out = (evaluated){.fast = true, .prepared = c->prepared};
        return LITRYN_OK;
    }
    /* A LEFT patch suppressed whole (reconstruction_index) needs text of its line before it. No
     * line starts at a space today (a break follows its spaces, prose collapses them), so this
     * states the measurement's precondition rather than a case a test reaches. */
    if (p.empty || (p.left_suppression == p.left_advance && start >= p.left_start))
    {
        ++w->prepared_fallback_empty;
        return LITRYN_OK;
    }
    litryn_layout_unit patch_stretch = 0;
    litryn_layout_unit patch_shrink = 0;
    if (!p.certified ||
        (p.spacing && !prepared_spacing(b, c->prepared, &patch_stretch, &patch_shrink)))
    {
        ++w->prepared_fallback_spacing;
        return LITRYN_OK;
    }
    evaluated result = {.prepared = c->prepared, .prepared_use = use};
    size_t retained = 0;
    tracked_pieces ending = {.after = &p.left_tracking};
    if (b->request->desired)
    {
        litryn_compose_cluster_view piece_view = {0};
        litryn_compose_prepared_clusters(c->prepared, &piece_view);
        ending.after_side = indexed_side(b, &piece_view);
    }
    TRY(fragment_facts(b, start, p.left_start, false, 0, p.left_advance, NULL, &p.left_head,
                       &p.left_head_retained, false, &ending, &result.facts[0], &eligible,
                       &retained));
    if (!eligible)
    {
        ++w->prepared_fallback_spacing;
        return LITRYN_OK;
    }
    TRY(add(result.facts[0].effective_natural_advance, -p.left_suppression,
            &result.facts[0].effective_natural_advance));
    TRY(add(result.facts[0].total_stretch, patch_stretch, &result.facts[0].total_stretch));
    TRY(add(result.facts[0].total_shrink, patch_shrink, &result.facts[0].total_shrink));
    fact_line(b, c, start, &result);
    TRY(tracking_facts(b, start, retained, NULL, c->prepared, &result, &eligible));
    TRY(fitting_facts(b, start, retained, p.left_start, NULL, c->prepared, &result, &eligible));
    if (!eligible)
    {
        return LITRYN_OK;
    }
    TRY(expansion_facts(b, start, start, retained, NULL, NULL, c->prepared, &p.left_head, &result));
    TRY(litryn_compose_prepared_prefix(c->prepared, &result.composed.prefix));
    ++w->prepared_reuse_edges;
    w->suppressed_patch_lines += p.left_suppression == p.left_advance;
    *out = result;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_prefix_facts(builder *b, candidate *c, size_t start,
                                            size_t segment_start, litryn_compose_prefix *prefix,
                                            evaluated *out)
{
    if (!prefix || (b->request->fitting && c->terminal &&
                    c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
                    litryn_optimizer_opportunity(b, c).separator_length))
    {
        return LITRYN_OK;
    }
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    ++w->compact_prefix_candidates;
    litryn_compose_prefix_facts incoming;
    litryn_compose_prefix_get_facts(prefix, &incoming);
    bool original = false;
    size_t visits = 0;
    ++w->prefix_identity_queries;
    litryn_compose_prefix_original(b->evaluator, prefix, &original, &visits);
    w->prefix_identity_visits += visits;
    if (!original && incoming.origin != LITRYN_COMPOSE_PREFIX_PREPARED_DISCRETIONARY)
    {
        ++w->compact_prefix_fallback_kind;
        return LITRYN_OK;
    }
    /* An incoming patch holding spaces (one ending its run, as a space between Latin and Hebrew
     * text in a left-to-right paragraph ends the Latin run) lends their original certificates
     * when each is proved original; the line must keep text after it (below). */
    const tracking_side *incoming_spaces = NULL;
    litryn_compose_cluster_view spaced = {0};
    if (!original && incoming.spacing)
    {
        litryn_compose_prefix_clusters(prefix, &spaced);
        incoming_spaces = indexed_side(b, &spaced);
    }
    if (!original && (!incoming.visible ||
                      (incoming.spacing && (!incoming_spaces || !incoming_spaces->spacing_valid))))
    {
        ++w->compact_prefix_fallback_spacing;
        return LITRYN_OK;
    }
    if (!original && !incoming.bidi)
    {
        ++w->compact_prefix_fallback_bidi;
        return LITRYN_OK;
    }
    if ((!original && !incoming.compact) || incoming.paragraph != c->line.paragraph ||
        incoming.logical_start != start || incoming.logical_end > c->line.visible_end ||
        c->line.visible_end <= start ||
        !litryn_flow_cluster_boundary(b->fast->flow, incoming.logical_end))
    {
        ++w->compact_prefix_fallback_topology;
        return LITRYN_OK;
    }
    bool discretionary = c->authored || c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
    bool reconstructed =
        !discretionary &&
        litryn_optimizer_opportunity(b, c).safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE &&
        b->options.reconstructed_spacing_intrinsic;
    size_t middle_end = c->line.visible_end;
    litryn_layout_unit left = 0;
    litryn_layout_unit left_suppression = 0;
    tracked_pieces pieces = {.before = &incoming.tracking,
                             .original = original,
                             .original_start = incoming.logical_start};
    litryn_compose_cluster_view piece_view = {0};
    litryn_fixed_tracking_span left_tracking = {0};
    litryn_flow_join left_join = {.run = SIZE_MAX};
    litryn_flow_join left_retained = {.run = SIZE_MAX};
    const litryn_flow_join *left_head = NULL;
    litryn_layout_unit patch_stretch = 0;
    litryn_layout_unit patch_shrink = 0;
    evaluated result = {.compact_prefix = true};
    litryn_linebreak_opportunity ordinary_value = {0};
    const litryn_linebreak_opportunity *ordinary = NULL;
    if (discretionary || reconstructed)
    {
        if ((!reconstructed && !b->options.discretionary_intrinsic) ||
            c->line.end != LITRYN_LINEFLOW_SOFT_WRAP)
        {
            return LITRYN_OK;
        }
        if (!c->preparation_checked)
        {
            TRY(prepare_candidate(b, c, segment_start));
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
        }
        if (!c->prepared)
        {
            return LITRYN_OK;
        }
        litryn_compose_prepared_facts p;
        litryn_compose_prepared_get(c->prepared, &p);
        if (!p.bounded_floor_valid)
        {
            ++w->compact_prefix_fallback_floor_certificate;
            ++w->prepared_fallback_prefix;
            return LITRYN_OK;
        }
        if (incoming.logical_end >= p.left_start)
        {
            ++w->compact_prefix_fallback_join;
            return LITRYN_OK;
        }
        litryn_line_plan_line line = c->line;
        line.logical_start = start;
        result.prepared_use =
            (litryn_compose_prepared_use){.incoming_prefix = true,
                                          .has_left_splice_floor = true,
                                          .left_splice_floor = incoming.logical_end};
        bool eligible;
        w->reconstruction_reuse_queries += p.reconstruction;
        TRY(litryn_compose_prepared_can_reuse(b->evaluator, c->prepared, &line, result.prepared_use,
                                              &eligible));
        if (!eligible)
        {
            ++w->compact_prefix_fallback_topology;
            return LITRYN_OK;
        }
        if (p.unavailable)
        {
            ++w->prepared_unavailable_edges;
            *out = (evaluated){.fast = true, .compact_prefix = true, .prepared = c->prepared};
            return LITRYN_OK;
        }
        if (!p.certified || p.empty ||
            (p.spacing && !prepared_spacing(b, c->prepared, &patch_stretch, &patch_shrink)))
        {
            ++w->compact_prefix_fallback_spacing;
            return LITRYN_OK;
        }
        result.prepared = c->prepared;
        middle_end = p.left_start;
        left = p.left_advance;
        left_suppression = p.left_suppression;
        left_tracking = p.left_tracking;
        left_join = p.left_head;
        left_retained = p.left_head_retained;
        left_head = &left_join;
        pieces.after = &left_tracking;
        if (b->request->desired)
        {
            litryn_compose_prepared_clusters(c->prepared, &piece_view);
            pieces.after_side = indexed_side(b, &piece_view);
        }
    }
    else
    {
        ordinary_value = litryn_optimizer_opportunity(b, c);
        ordinary = &ordinary_value;
        if (ordinary->safety != LITRYN_LINEBREAK_SHAPE_SAFE)
        {
            return LITRYN_OK;
        }
    }
    /* The tracking sides are read only now: preparing this candidate above appends to them,
     * which may move them (a side is kept by its index, the view's cache_index). */
    if (incoming_spaces)
    {
        incoming_spaces = indexed_side(b, &spaced);
    }
    if (!original && b->request->desired)
    {
        litryn_compose_prefix_clusters(prefix, &piece_view);
        pieces.before_side = indexed_side(b, &piece_view);
    }
    bool eligible;
    size_t retained = 0;
    TRY(fragment_facts(b, incoming.logical_end, middle_end,
                       !discretionary && !reconstructed && c->line.end == LITRYN_LINEFLOW_SOFT_WRAP,
                       incoming.natural_advance, left, &incoming.tail, left_head,
                       left_head ? &left_retained : NULL, true, &pieces, &result.facts[0],
                       &eligible, &retained));
    /* A space ending the incoming patch is suppressed only where the line keeps no text after
     * it, which the middle's facts cannot see: such a line stays exact. */
    bool spaced_end = incoming_spaces != NULL;
    size_t prefix_end = 0;
    if (original && eligible &&
        litryn_flow_cluster_find(b->fast->flow, incoming.logical_end, &prefix_end) && prefix_end)
    {
        const space_point *last = SPACE_AT(b, prefix_end - 1);
        spaced_end = !last || last->ordinary || last->discarded;
    }
    if (!eligible || (spaced_end && retained <= incoming.logical_end))
    {
        ++w->compact_prefix_fallback_spacing;
        return LITRYN_OK;
    }
    TRY(add(result.facts[0].effective_natural_advance, -left_suppression,
            &result.facts[0].effective_natural_advance));
    TRY(add(result.facts[0].total_stretch, patch_stretch, &result.facts[0].total_stretch));
    TRY(add(result.facts[0].total_shrink, patch_shrink, &result.facts[0].total_shrink));
    if (incoming_spaces)
    {
        TRY(add(result.facts[0].total_stretch, incoming_spaces->space_stretch,
                &result.facts[0].total_stretch));
        TRY(add(result.facts[0].total_shrink, incoming_spaces->space_shrink,
                &result.facts[0].total_shrink));
    }
    if (original)
    {
        litryn_justification_line prefix_facts;
        size_t prefix_retained;
        /* The incoming patch's own width, which lacks its letter spacing. */
        TRY(fragment_facts(b, start, incoming.logical_end, false, 0, 0, NULL, NULL, NULL, true,
                           NULL, &prefix_facts, &eligible, &prefix_retained));
        if (!eligible || prefix_facts.natural_advance != incoming.natural_advance)
        {
            return LITRYN_OK;
        }
        TRY(add(result.facts[0].total_stretch, prefix_facts.total_stretch,
                &result.facts[0].total_stretch));
        TRY(add(result.facts[0].total_shrink, prefix_facts.total_shrink,
                &result.facts[0].total_shrink));
    }
    fact_line(b, c, start, &result);
    TRY(tracking_facts(b, original ? start : incoming.logical_end, retained,
                       original ? NULL : prefix, result.prepared, &result, &eligible));
    TRY(fitting_facts(b, original ? start : incoming.logical_end, retained, middle_end,
                      original ? NULL : prefix, result.prepared, &result, &eligible));
    if (!eligible)
    {
        return LITRYN_OK;
    }
    TRY(expansion_facts(b, original ? start : incoming.logical_end, incoming.logical_end, retained,
                        original ? NULL : prefix, &incoming.tail, result.prepared, left_head,
                        &result));
    if (original)
    {
        ++w->prefix_identity_reuses;
        w->spaced_prefix_lines += spaced_end;
    }
    w->suppressed_patch_lines += result.prepared && left_suppression == left;
    if (discretionary || reconstructed)
    {
        TRY(litryn_compose_prepared_prefix(c->prepared, &result.composed.prefix));
        ++w->compact_prefix_prepared_edges;
        ++w->prepared_reuse_edges;
    }
    else
    {
        ++w->compact_prefix_safe_edges;
        if (c->terminal && ordinary->separator_length)
        {
            result.count = 2;
            result.facts[1].target_advance = b->following_measure;
            result.lines[1] =
                (litryn_line_compose_line){.paragraph = c->line.paragraph,
                                           .logical_start = c->line.consumed_boundary,
                                           .consumed_boundary = c->line.consumed_boundary,
                                           .end = LITRYN_LINEFLOW_PARAGRAPH_END};
        }
    }
    *out = result;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_fast_edge(builder *b, candidate *c, size_t start,
                                         size_t segment_start, litryn_compose_prefix *prefix,
                                         evaluated *edge)
{
    TRY(prefix ? litryn_optimizer_prefix_facts(b, c, start, segment_start, prefix, edge)
               : litryn_optimizer_fast_facts(b, c, start, NULL, edge));
    if (!edge->fast && !prefix)
    {
        TRY(prepared_facts(b, c, start, segment_start, prefix, edge));
    }
    return LITRYN_OK;
}

bool litryn_optimizer_fast_widening(const builder *b)
{
    /* Without the index, the engine the search measures this story with. */
    const litryn_flow_engine *flow =
        b->fast ? b->fast->flow
                : litryn_compose_evaluator_flow(b->evaluator, b->request->max_inline_advance);
    return flow && !litryn_flow_tracking_negative(flow) && !litryn_flow_desired_negative(flow);
}

litryn_result litryn_optimizer_fast_select(builder *b, const state *s)
{
    if (!b->fast)
    {
        return s->prepare_selected || s->prepared || s->fast_records ? LITRYN_ERROR_INVALID_ARGUMENT
                                                                     : LITRYN_OK;
    }
    if (s->fast_records && b->request->expansion_policy)
    {
        const expansion_selection x = {.line = b->result->line_count - 1,
                                       .range = s->expansion_range};
        TRY(litryn_vector_append(&b->fast->expansion_selections, &x, 1));
    }
    litryn_compose_prepared_boundary *boundary = s->prepared;
    if (s->prepare_selected)
    {
        candidate *c = &((candidate *)b->candidates.data)[s->candidate];
        if (!c->preparation_checked)
        {
            TRY(prepare_candidate(b, c, b->fast->segment_start));
        }
        boundary = c->prepared;
        if (!boundary)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Its search had prepared it. */
        }
    }
    if (boundary)
    {
        prepared_selection selected = {
            .line = b->result->line_count - 1, .boundary = boundary, .use = s->prepared_use};
        TRY(litryn_vector_append(&b->fast->selected, &selected, 1));
    }
    return LITRYN_OK;
}

size_t litryn_optimizer_fast_selected(const builder *b)
{
    return b->fast ? b->fast->selected.length : 0;
}

void litryn_optimizer_fast_rewind(builder *b, size_t selected)
{
    if (b->fast && selected <= b->fast->selected.length)
    {
        litryn_vector *ranges = &b->fast->expansion_selections;
        const expansion_selection *entries = ranges->data;
        while (ranges->length && entries[ranges->length - 1].line >= b->result->line_count)
        {
            --ranges->length;
        }
        b->fast->selected.length = selected;
        if (selected < b->fast->selected_kept)
        {
            b->fast->selected_kept = selected;
        }
    }
}

litryn_result litryn_optimizer_prepared_verify(builder *b)
{
    if (!b->fast)
    {
        return LITRYN_OK;
    }
    b->report.interactive.expansion_selected_lines = b->fast->expansion_selections.length;
    TRY(points_release(b)); /* The search is over: what the checks read stays. */
    const prepared_selection *selected = b->fast->selected.data;
    for (size_t i = 0; i < b->fast->selected.length; ++i)
    {
        bool matches = false;
        litryn_compose_prepared_facts facts;
        litryn_compose_prepared_get(selected[i].boundary, &facts);
        const litryn_paragraph_optimizer_line planned =
            litryn_paragraph_optimizer_line_at(b->result, selected[i].line);
        if (facts.reconstruction)
        {
            ++b->report.interactive.reconstruction_verifications;
        }
        ++b->report.interactive.selected_certificate_verifications;
        TRY(litryn_compose_prepared_verify(b->evaluator, selected[i].boundary, &planned.selected,
                                           selected[i].use, b->request->discretionary_policy,
                                           b->request->discretionary_user, &matches));
        if (!matches)
        {
            ++b->report.interactive.certificate_mismatches;
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* The opportunities of one searched line against the spaces its search kept. */
static litryn_result verify_line(builder *b, const litryn_line_compose_view *composed,
                                 litryn_justification_reader *reader, size_t line, size_t first,
                                 size_t count)
{
    for (size_t i = first; i < first + count; ++i)
    {
        const litryn_spacing_opportunity opportunity =
            litryn_justification_opportunity_at(reader, i);
        const litryn_spacing_opportunity *o = &opportunity;
        if (o->line != line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (o->line_end_suppressed)
        {
            continue;
        }
        const size_t index = litryn_flow_cluster_lower(
            b->fast->flow, litryn_line_compose_cluster_at(composed, o->cluster).logical_start);
        const kept_space *k = b->fast->spaces.data;
        size_t lo = 0;
        size_t hi = b->fast->spaces.length;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (k[mid].cluster < index)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        const litryn_spacing_capacity none = {0};
        const litryn_spacing_capacity *p =
            lo < b->fast->spaces.length && k[lo].cluster == index ? &k[lo].capacity : &none;
        if (p->adjustable != o->adjustable || p->stretch != o->stretch || p->shrink != o->shrink)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* A held selection was verified when first searched. */
static bool fast_selected(const litryn_paragraph_optimizer_result *r, size_t line)
{
    size_t index;
    const litryn_paragraph_optimizer_line *ls = r->lines.data;
    return !litryn_plan_ranges_held(&r->held_lines, line, &index) && ls[index].fast_selection;
}

litryn_result litryn_optimizer_fast_verify(builder *b, const litryn_justification_view *v,
                                           size_t first_line, size_t end_line)
{
    if (!b->fast)
    {
        return LITRYN_OK;
    }
    TRY(points_release(b));
    if (end_line > v->line_count || end_line > b->result->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_compose_view composed;
    TRY(litryn_line_compose_get(b->result->composition, &composed));
    litryn_justification_reader reader = {.view = v};
    for (size_t line = first_line; line < end_line; ++line)
    {
        if (!fast_selected(b->result, line))
        {
            continue;
        }
        const litryn_justification_line l = litryn_justification_line_at(&reader, line);
        TRY(verify_line(b, &composed, &reader, line, l.first_opportunity, l.opportunity_count));
    }
    return LITRYN_OK;
}

/* State equality remains value equality. Evaluation reuse also respects the
 * operation-local origin restriction: an exact-produced value must not borrow a
 * prepared value's compact eligibility merely because their signatures match.
 * An already-exact evaluation remains reusable across value-equal origins. */
bool litryn_optimizer_same_evaluation_prefix(const litryn_compose_prefix *a,
                                             const litryn_compose_prefix *z, bool compact)
{
    if (compact && a && z)
    {
        litryn_compose_prefix_facts af;
        litryn_compose_prefix_facts zf;
        litryn_compose_prefix_get_facts(a, &af);
        litryn_compose_prefix_get_facts(z, &zf);
        if (af.origin != zf.origin)
        {
            return false;
        }
    }
    return litryn_compose_prefix_equal(a, z);
}

/* Finalize the active frontier once per destination, scanning only already
 * admitted states. With no incoming reconstruction prefix and no fitness
 * demerits, states alike in their hyphen run and whether their line ends in a
 * hyphen (all the consecutive- and final-hyphen demerits read) have identical
 * future facts and increments on every outgoing edge. Keep all stored states (and
 * their stable indices) for replay; only the active expansion is represented by
 * its best ordered predecessor. A componentwise ceiling preserves
 * checked-arithmetic refusal on losing paths. Fitness demerits, adjustment
 * environments (including inactive controls), varying placement and transformed
 * prefixes retain their existing traversal and independent work controls. */
static bool frontier_folds(const builder *b)
{
    const litryn_paragraph_scoring *cost = &b->request->scoring;
    return !b->request->line_measure_count && !b->request->expansion_policy &&
           !b->request->tracking_policy && !b->request->fitting &&
           !b->options.expansion_intrinsic && !b->options.tracking_intrinsic &&
           !b->options.fitting_intrinsic && (!b->request->flow || b->forced_capture) &&
           !cost->adjacent_fitness_demerits;
}

static active_group frontier(builder *b, active_group group)
{
    if (group.count < 2 || !frontier_folds(b))
    {
        return group;
    }
    const state *states = b->states.data;
    group.best = group.first;
    for (size_t i = group.first; i < group.first + group.count; ++i)
    {
        /* A run of hyphenated lines (hyphenate_limit) bars edges from one state and not from
         * another, and a line ending in a hyphen costs the next one's hyphen more, so their
         * futures differ. */
        if (states[i].prefix || states[i].hyphens != states[group.first].hyphens ||
            states[i].discretionary != states[group.first].discretionary)
        {
            return group;
        }
        state value = states[i];
        state best = states[group.best];
        /* The next edge's tie is the predecessor's state index, not its parent. */
        value.predecessor = i;
        best.predecessor = group.best;
        if (litryn_optimizer_better(b, &value, &best))
        {
            group.best = i;
        }
        if (states[i].score > group.score)
        {
            group.score = states[i].score;
        }
        if (states[i].parts > group.parts)
        {
            group.parts = states[i].parts;
        }
        if (states[i].overflow > group.overflow)
        {
            group.overflow = states[i].overflow;
        }
        if (states[i].automatic > group.automatic)
        {
            group.automatic = states[i].automatic;
        }
        if (states[i].discretionaries > group.discretionaries)
        {
            group.discretionaries = states[i].discretionaries;
        }
        if (states[i].lines > group.lines)
        {
            group.lines = states[i].lines;
        }
    }
    const state *best = &states[group.best];
    group.guard = group.score != best->score || group.parts != best->parts ||
                  group.overflow != best->overflow || group.automatic != best->automatic ||
                  group.discretionaries != best->discretionaries || group.lines != best->lines;
    group.folded = !group.guard || group.count > 2;
    group.shared = true;
    return group;
}

/* Fit-first ranks summed overflow before everything else, and overflow is additive
 * and independent of adjustment history. Splitting an overfull line at a legal
 * break therefore strictly lowers a complete path's rank (PARAGRAPH_OPTIMIZATION,
 * "Width retirement"). Glyph scaling's capacity sums along a line only where every run's is
 * certified: a withheld run asks the policy about each slice, which may answer each width
 * differently.
 *
 * Protrusion keeps the exchange. A line's target is its measure T plus the allowances it counts
 * (both edges' when optically justified, else its placement's), each at least 0 and at most its
 * edge cluster's natural advance (fitting_facts refuses more). Take the retired line W from i to
 * d, its head A from i to the midpoint m, and the line B from m to d; c is compressed width and
 * e(X) what X's target adds to T. A and W start at one place with one left edge, and a
 * paragraph sets its placement and justification, so every allowance W counts at its start A
 * counts too (A is soft, so justified wherever W is): e(W) - e(A) is at most W's allowance at
 * its end cluster R. R ends B too: where R is not B's only cluster, W's allowance there is B's,
 * and where it is, B's right allowance is W's or, where its left leaves less, the rest of R's
 * advance, so B's two together are at least W's (an allowance is at most the advance). So
 * e(W) - e(A) <= h, B's two allowances, whichever B counts. With
 * c(W) >= c(A) + c(B) - 1 (the midpoint's check) and A overfull, the split's overflow
 * over(A) + over(B) is below over(W) where c(B) - h >= 2 (over(B) = 0) and h <= T - 2
 * (over(B) > 0): retirement_discharged checks both with RETIREMENT_MARGIN. A line of one
 * cluster takes at its right only what its left leaves, so a head A of one cluster may count
 * less at its start than W (at the right, in right-to-left text): such a line is no midpoint's
 * (retirement_midpoint). Placement that follows a line's page side follows its start, which W
 * and A share; a line beside a drop cap, which hangs nothing at the cap's side, is in a
 * paragraph this search does not run. */
static bool retirement_applies(const builder *b, size_t paragraph)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    if (b->options.complete_traversal || b->body_measure <= RETIREMENT_MARGIN ||
        b->first_measure <= RETIREMENT_MARGIN)
    {
        return false;
    }
    if (!q->expansion_policy)
    {
        return true;
    }
    if (!expansion_indexed(b) || paragraph >= b->text.paragraph_count)
    {
        return false;
    }
    const litryn_typesetting_paragraph p_shaped =
        litryn_typesetting_paragraph_at(&b->text, paragraph);
    const litryn_typesetting_paragraph *p = &p_shaped;
    const litryn_font_expansion_intrinsic_certificate *certificates = b->fast->expansion.data;
    for (size_t r = p->first_run; r < p->first_run + p->run_count; ++r)
    {
        if (r >= b->fast->expansion.length || !certificates[r].certified)
        {
            return false;
        }
    }
    return true;
}

/* Rounding a joined line's glyph scaling can gain over its parts': each run's capacity is its
 * measured slice's floor, and one slice joining two measures within rounding of their sum. */
#define EXPANSION_JOIN_MARGIN ((litryn_layout_unit)8)

/* The exchange midpoint: a shape-safe soft base break where a line running on past it holds
 * at least the compressed widths of its two parts. The suppressed suffix there [kept, next)
 * joins the line: it is set at its width less every capacity it brings (word spacing's shrink,
 * glyph scaling's, the letter spacing of the pairs it closes), with its desired spacing, and the
 * part's last tracked cluster takes its fixed letter spacing again (at least the least amount
 * any cluster takes). The sum must not be negative (PARAGRAPH_OPTIMIZATION, "Width
 * retirement"). */
static litryn_result retirement_midpoint(builder *b, const candidate *c, size_t start,
                                         const evaluated *edge, bool *out,
                                         litryn_layout_unit *estimate)
{
    *out = false;
    if (c->mandatory || c->authored || c->line.source != LITRYN_LINE_PLAN_BASE_OPPORTUNITY ||
        c->line.end != LITRYN_LINEFLOW_SOFT_WRAP || !edge->fast || edge->prepared ||
        edge->count != 1 ||
        litryn_optimizer_opportunity(b, c).safety != LITRYN_LINEBREAK_SHAPE_SAFE)
    {
        return LITRYN_OK;
    }
    litryn_flow_engine *flow = b->fast->flow;
    const size_t next = litryn_flow_cluster_lower(flow, c->line.visible_end);
    const space_point *at_last = next ? SPACE_AT(b, next - 1) : NULL;
    if (!at_last)
    {
        return LITRYN_OK;
    }
    const litryn_justification_line *f = &edge->facts[0];
    const size_t kept = litryn_flow_cluster_lower(flow, at_last->suffix);
    const space_point *at_kept = next > kept ? SPACE_AT(b, kept) : NULL;
    if ((next > kept && !at_kept) ||
        (b->request->fitting && kept < litryn_flow_cluster_lower(flow, start) + 2))
    {
        return LITRYN_OK; /* A line of one cluster may hang less at its start than a longer one. */
    }
    litryn_layout_unit joined = f->natural_advance - f->effective_natural_advance;
    if (next > kept)
    {
        joined -= at_last->shrink_after - at_kept->shrink_before;
    }
    const litryn_paragraph_optimizer_request *q = b->request;
    if (q->expansion_policy)
    {
        const litryn_font_expansion_intrinsic_certificate *certificates = b->fast->expansion.data;
        litryn_u32 ppm = 0;
        for (size_t i = kept; i < next; ++i)
        {
            const size_t run = litryn_typesetting_cluster_at(&b->text, i).run;
            if (run >= b->fast->expansion.length || !certificates[run].certified)
            {
                return LITRYN_OK;
            }
            ppm =
                certificates[run].limit.shrink_ppm > ppm ? certificates[run].limit.shrink_ppm : ppm;
        }
        const litryn_layout_unit width = f->natural_advance - f->effective_natural_advance;
        litryn_layout_unit grown = 0;
        litryn_layout_unit scaled = 0;
        if (width > 0)
        {
            TRY(litryn_expansion_capacity(
                width, (litryn_font_expansion_limit){.adjustable = true, .shrink_ppm = ppm}, &grown,
                &scaled));
        }
        joined -= scaled + EXPANSION_JOIN_MARGIN;
    }
    if (q->tracking_policy)
    {
        const tracking_point *before = kept ? TRACKING_AT(b, kept - 1) : NULL;
        const tracking_point *after = TRACKING_AT(b, next);
        if (!before || !after || before->bad_after != after->bad_after ||
            before->uncertified != after->uncertified)
        {
            return LITRYN_OK;
        }
        tracking_total pairs;
        litryn_layout_unit shrink;
        TRY(tracking_total_difference(after->shrink, before->shrink, &pairs));
        TRY(tracking_total_narrow(pairs, &shrink));
        joined -= shrink;
    }
    litryn_fixed_tracking_span suffix;
    TRY(litryn_flow_tracking_span(flow, kept, next, &suffix));
    if (suffix.any)
    {
        return LITRYN_OK; /* No suppressed cluster is tracked today. */
    }
    TRY(add(joined, litryn_flow_tracking_floor(flow), &joined));
    if (litryn_flow_desired_any(flow))
    {
        litryn_layout_unit desired;
        TRY(litryn_flow_desired_change(flow, kept, next, next - 1, next, &desired));
        TRY(add(joined, desired, &joined));
    }
    *estimate = joined;
    *out = joined >= 0;
    return LITRYN_OK;
}

/* Compressed width of an ordinary original range: its advance less the shrink of
 * every space in it, as an interior piece of a longer line. */
static litryn_result compressed_range(const builder *b, size_t from, size_t to,
                                      litryn_layout_unit *out, bool *valid)
{
    litryn_flow_engine *flow = b->fast->flow;
    *out = 0;
    *valid = litryn_flow_cluster_boundary(flow, from) && litryn_flow_cluster_boundary(flow, to);
    const size_t first = *valid ? litryn_flow_cluster_lower(flow, from) : 0;
    const size_t last = *valid ? litryn_flow_cluster_lower(flow, to) : 0;
    if (first >= last)
    {
        return LITRYN_OK;
    }
    const space_point *at_first = SPACE_AT(b, first);
    const space_point *at_last = SPACE_AT(b, last - 1);
    if (!at_first || !at_last || at_last->bad_after != at_first->bad_before ||
        at_last->unsuppressed_after != at_first->unsuppressed_before)
    {
        *valid = false;
        return LITRYN_OK;
    }
    TRY(litryn_flow_measure_range(flow, from, to, out));
    *out -= at_last->shrink_after - at_first->shrink_before;
    return LITRYN_OK;
}

/* The most glyph scaling and letter spacing can take from the longer line beyond what they take
 * from the shorter one: all of the patch's (its fragments' glyph scaling, its pairs' letter spacing
 * and the pair joining it to the original text before it), and where an original piece
 * [from, to) is added, the piece's glyph scaling at its runs' largest certified limit with the
 * rounding of joining it, and the letter spacing of the pairs from the shorter line's last kept
 * cluster before it to the piece's end. *valid false when some capacity is not certified there. */
static litryn_result retirement_capacities(builder *b, size_t paragraph,
                                           const litryn_compose_prepared_boundary *patch,
                                           size_t left_start, size_t from, size_t to, bool *valid,
                                           litryn_layout_unit *out)
{
    *out = 0;
    *valid = false;
    const litryn_paragraph_optimizer_request *q = b->request;
    litryn_flow_engine *flow = b->fast->flow;
    const size_t piece_first = litryn_flow_cluster_lower(flow, from);
    const size_t piece_end = litryn_flow_cluster_lower(flow, to);
    if (q->expansion_policy)
    {
        litryn_paragraph_expansion_line line = {0};
        expansion_query query = {.b = b, .line = &line, .valid = true};
        const litryn_shaped_fragment *fragments;
        size_t count;
        litryn_compose_prepared_fragments(patch, &fragments, &count);
        for (size_t i = 0; i < count && query.valid; ++i)
        {
            TRY(expansion_fragment(&query, &fragments[i], SIZE_MAX));
        }
        if (!query.valid)
        {
            return LITRYN_OK;
        }
        const litryn_font_expansion_intrinsic_certificate *certificates = b->fast->expansion.data;
        litryn_u32 ppm = 0;
        for (size_t i = piece_first; i < piece_end; ++i)
        {
            const size_t run = litryn_typesetting_cluster_at(&b->text, i).run;
            if (run >= b->fast->expansion.length || !certificates[run].certified)
            {
                return LITRYN_OK;
            }
            ppm =
                certificates[run].limit.shrink_ppm > ppm ? certificates[run].limit.shrink_ppm : ppm;
        }
        litryn_layout_unit width = 0;
        litryn_layout_unit grown = 0;
        litryn_layout_unit scaled = 0;
        if (piece_first < piece_end)
        {
            TRY(litryn_flow_measure_range(flow, from, to, &width));
        }
        if (width > 0)
        {
            TRY(litryn_expansion_capacity(
                width, (litryn_font_expansion_limit){.adjustable = true, .shrink_ppm = ppm}, &grown,
                &scaled));
        }
        TRY(add(*out, line.shrink, out));
        TRY(add(*out, scaled + EXPANSION_JOIN_MARGIN, out));
    }
    if (q->tracking_policy)
    {
        litryn_compose_cluster_view v = {0};
        litryn_compose_prepared_clusters(patch, &v);
        const size_t first = litryn_flow_cluster_lower(flow, left_start);
        if (!v.clusters || v.cache_index >= b->fast->tracking_sides.length || !first ||
            paragraph >= b->text.paragraph_count ||
            litryn_typesetting_paragraph_at(&b->text, paragraph).base_level & 1)
        {
            return LITRYN_OK;
        }
        const tracking_side *side =
            &((const tracking_side *)b->fast->tracking_sides.data)[v.cache_index];
        const tracking_point *joined = TRACKING_AT(b, first - 1);
        if (!side->valid || !joined || !joined->valid)
        {
            return LITRYN_OK;
        }
        litryn_layout_unit amount;
        TRY(tracking_total_narrow(side->shrink, &amount));
        TRY(add(*out, amount, out));
        if (side->count)
        {
            litryn_tracking_intrinsic_certificate cert;
            ++b->report.interactive.tracking_intrinsic_cross_calls;
            TRY(tracking_pair(b, paragraph, joined->cluster, side->first, &cert));
            if (!cert.certified || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
            TRY(add(*out, cert.capacity.shrink, out));
        }
        if (piece_first < piece_end)
        {
            const tracking_point *before = piece_first ? TRACKING_AT(b, piece_first - 1) : NULL;
            const tracking_point *after = TRACKING_AT(b, piece_end - 1);
            if (!before || !after || before->bad_after != after->bad_after ||
                before->uncertified != after->uncertified)
            {
                return LITRYN_OK;
            }
            tracking_total pairs;
            TRY(tracking_total_difference(after->shrink, before->shrink, &pairs));
            TRY(tracking_total_narrow(pairs, &amount));
            TRY(add(*out, amount, out));
        }
    }
    *valid = true;
    return LITRYN_OK;
}

/* Desired spacing (LANGUAGE §6) the longer line has beyond the shorter one, exactly: the
 * original text's to the patch's start instead of to the kept end before cluster next, the
 * patch's own and the pair joining the two; added to *gained. */
static litryn_result retirement_desired(builder *b, const litryn_compose_prepared_boundary *patch,
                                        size_t left_start, size_t tail, size_t next, bool *valid,
                                        litryn_layout_unit *gained)
{
    litryn_flow_engine *flow = b->fast->flow;
    litryn_compose_cluster_view v = {0};
    litryn_compose_prepared_clusters(patch, &v);
    const tracking_side *side = indexed_side(b, &v);
    const size_t end = litryn_flow_cluster_lower(flow, left_start);
    *valid = side && side->desired_valid && end && next;
    if (!*valid)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit change;
    TRY(litryn_flow_desired_change(flow, litryn_flow_cluster_lower(flow, tail), end, next - 1,
                                   end - 1, &change));
    TRY(add(*gained, change, gained));
    TRY(add(*gained, side->desired, gained));
    litryn_desired_class last;
    TRY(litryn_flow_desired_class(flow, end - 1, &last));
    TRY(litryn_desired_pair(&last, &side->desired_first, &change));
    return add(*gained, change, gained);
}

/* What protrusion may let the retired line hang beyond the split (retirement_applies): the two
 * allowances h of the line from the midpoint, false where they are not known or exceed the measure
 * less the margin. */
static bool retirement_hang(const builder *b, const litryn_justification_line *f,
                            litryn_layout_unit *hang)
{
    *hang = 0;
    if (!b->request->fitting)
    {
        return true;
    }
    if (!f->optically_fitted ||
        f->optical_left > b->body_measure - RETIREMENT_MARGIN - f->optical_right)
    {
        return false;
    }
    *hang = f->optical_left + f->optical_right;
    return true;
}

/* A midpoint's own edge discharges every exchange through it at this destination:
 * it is legal, its line fits within the exchange inequality, and the longer line
 * holds strictly more compressed material. A certified refusal refuses the longer
 * line too. A line starting inside a certified LEFT patch is composed exactly, yet
 * every retired start lies before that patch and reuses it; the longer line then
 * replaces the midpoint's tail by the patch, which must be strictly wider. */
static litryn_result retirement_discharged(builder *b, const candidate *c, size_t start,
                                           size_t retired_start, const evaluated *edge, bool *out,
                                           litryn_layout_unit *estimate)
{
    const litryn_justification_line *f = &edge->facts[0];
    const litryn_layout_unit compressed = f->effective_natural_advance - f->total_shrink;
    *out = false;
    const litryn_paragraph_optimizer_request *q = b->request;
    litryn_layout_unit hang = 0;
    if (edge->fast)
    {
        /* Glyph scaling's and letter spacing's capacities shrink the line further; a refusal by
         * a patch's glyph scaling need not refuse the longer line, which has another prefix.
         * Protrusion may let the longer line hang its end where this one hangs its edges. */
        *estimate = compressed - edge->expansion[0].shrink - edge->tracking[0].shrink;
        if (!edge->usable)
        {
            *out = !q->expansion_policy;
            return LITRYN_OK;
        }
        const bool hung = retirement_hang(b, f, &hang);
        *estimate -= hang;
        *out = hung && *estimate >= RETIREMENT_MARGIN;
        return LITRYN_OK;
    }
    if (!edge->usable || !c->prepared || compressed > b->search_measure ||
        !retirement_hang(b, f, &hang))
    {
        return LITRYN_OK;
    }
    litryn_compose_prepared_facts p;
    litryn_compose_prepared_get(c->prepared, &p);
    litryn_layout_unit stretch = 0;
    litryn_layout_unit shrink = 0;
    if (!p.certified || p.unavailable || p.empty || p.left_start <= retired_start ||
        (p.spacing && !prepared_spacing(b, c->prepared, &stretch, &shrink)))
    {
        return LITRYN_OK;
    }
    const size_t index = litryn_flow_cluster_lower(b->fast->flow, start);
    const space_point *before = index ? SPACE_AT(b, index - 1) : NULL;
    if (!before)
    {
        return LITRYN_OK;
    }
    /* The shorter line ends at the midpoint less the spaces it suppresses there, as a line's
     * measurement suppresses them: only after an ordinary or discarded space. After any other
     * break (a hard hyphen's) it keeps its last cluster, which the longer line has too. */
    const size_t tail = before->ordinary || before->discarded ? before->suffix : start;
    litryn_layout_unit gained = p.left_advance - p.left_suppression - shrink;
    litryn_layout_unit piece = 0;
    bool valid = false;
    TRY(compressed_range(b, p.left_start < tail ? p.left_start : tail,
                         p.left_start < tail ? tail : p.left_start, &piece, &valid));
    /* Fixed letter spacing (LANGUAGE §6): the patch ends the longer line, so its last tracked
     * cluster takes none; a piece taken away counts the most its spacing can add there, one added
     * the least, and the cluster that ended the shorter line takes its own again, at least the
     * least amount any takes, so the gain is never overstated. */
    litryn_fixed_tracking_span span;
    TRY(litryn_flow_tracking_span(
        b->fast->flow,
        litryn_flow_cluster_lower(b->fast->flow, p.left_start < tail ? p.left_start : tail),
        litryn_flow_cluster_lower(b->fast->flow, p.left_start < tail ? tail : p.left_start),
        &span));
    TRY(add(gained, p.left_tracking.sum - p.left_tracking.last, &gained));
    TRY(add(gained, litryn_flow_tracking_floor(b->fast->flow), &gained));
    const litryn_layout_unit most = span.last < 0 ? span.sum - span.last : span.sum;
    const litryn_layout_unit least = span.last > 0 ? span.sum - span.last : span.sum;
    TRY(add(piece, p.left_start < tail ? most : least, &piece));
    gained += p.left_start < tail ? -piece : piece;
    if (valid && (q->expansion_policy || q->tracking_policy))
    {
        /* A piece taken away takes its capacities with it, which only lowers the shorter line. */
        litryn_layout_unit taken = 0;
        TRY(retirement_capacities(b, c->line.paragraph, c->prepared, p.left_start, tail,
                                  p.left_start < tail ? tail : p.left_start, &valid, &taken));
        gained -= taken;
    }
    if (valid && litryn_flow_desired_any(b->fast->flow))
    {
        TRY(retirement_desired(b, c->prepared, p.left_start, tail, index, &valid, &gained));
    }
    *estimate = gained - hang;
    *out = valid && *estimate >= RETIREMENT_MARGIN;
    return LITRYN_OK;
}

/* What a cluster's or a run's rounding can take from the dead-start bound: one unit for a range's
 * width against the difference of two prefixes' (each a magnitude of its run's signed sum), one for
 * glyph scaling's capacity against its share of the prefixes' (PARAGRAPH_OPTIMIZATION "Dead
 * starts"). */
#define DEAD_ROUNDING ((litryn_layout_unit)2)

/* W less its glyph scaling's capacity at `ppm`, rounded up. */
static litryn_layout_unit dead_scaled(litryn_layout_unit width, litryn_u32 ppm)
{
    const litryn_layout_unit million = 1000000;
    const litryn_layout_unit taken =
        width / million * (litryn_layout_unit)ppm +
        ((width % million) * (litryn_layout_unit)ppm + million - 1) / million;
    return width - taken;
}

/* The dead-start bound of the paragraph being searched (dead_start). At each cluster boundary k
 * from its first cluster: H(k) = the width of the clusters before k, less glyph scaling's largest
 * certified capacity on it, less the word spacing shrink before k, less DEAD_ROUNDING and
 * EXPANSION_JOIN_MARGIN for each run begun before k; and its least from k on. With protrusion, the
 * largest natural advance of a cluster (dead_widest), what an end may hang. None where a line's
 * compressed width reads what H does not: letter spacing, fixed or tracked, desired spacing, or a
 * space or a glyph scaling run whose capacity is not certified. */
static litryn_result dead_bound(builder *b, size_t paragraph)
{
    litryn_optimizer_fast_index *f = b->fast;
    if (f->dead_paragraph == paragraph)
    {
        return LITRYN_OK;
    }
    f->dead_paragraph = paragraph;
    f->dead_usable = false;
    litryn_vector_clear(&f->dead_value);
    litryn_vector_clear(&f->dead_least);
    litryn_flow_engine *flow = f->flow;
    const litryn_paragraph_optimizer_request *q = b->request;
    if (paragraph >= b->text.paragraph_count || q->tracking_policy ||
        litryn_flow_desired_any(flow) || litryn_flow_tracking_floor(flow) != 0 ||
        litryn_flow_tracking_negative(flow))
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_paragraph p_shaped =
        litryn_typesetting_paragraph_at(&b->text, paragraph);
    const litryn_typesetting_paragraph *p = &p_shaped;
    if (!p->run_count)
    {
        return LITRYN_OK;
    }
    const size_t first = litryn_typesetting_run_at(&b->text, p->first_run).first_cluster;
    const litryn_typesetting_run_view final_at =
        litryn_typesetting_run_at(&b->text, p->first_run + p->run_count - 1);
    const litryn_typesetting_run_view *final = &final_at;
    const size_t end = final->first_cluster + final->record->cluster_count;
    litryn_u32 ppm = 0;
    for (size_t r = p->first_run; q->expansion_policy && r < p->first_run + p->run_count; ++r)
    {
        const litryn_font_expansion_intrinsic_certificate *certificates = f->expansion.data;
        if (r >= f->expansion.length || !certificates[r].certified)
        {
            return LITRYN_OK;
        }
        ppm = certificates[r].limit.shrink_ppm > ppm ? certificates[r].limit.shrink_ppm : ppm;
    }
    const space_point *at_first = end > first ? SPACE_AT(b, first) : NULL;
    const space_point *at_end = end > first ? SPACE_AT(b, end - 1) : NULL;
    if (!at_first || !at_end || at_end->bad_after != at_first->bad_before || ppm >= 1000000)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve(&f->dead_value, end - first + 1));
    TRY(litryn_vector_reserve(&f->dead_least, end - first + 1));
    f->dead_value.length = f->dead_least.length = end - first + 1;
    litryn_layout_unit *value = f->dead_value.data;
    const size_t start_byte = litryn_typesetting_cluster_at(&b->text, first).logical_start;
    litryn_layout_unit widest = 0;
    for (size_t k = first; k <= end; ++k)
    {
        const litryn_typesetting_cluster at =
            litryn_typesetting_cluster_at(&b->text, k < end ? k : end - 1);
        const size_t byte =
            k < end ? at.logical_start : (size_t)at.logical_start + at.logical_length;
        litryn_layout_unit width = 0;
        TRY(litryn_flow_measure_found(flow, start_byte, first, byte, k, &width));
        if (q->fitting && k < end)
        {
            const tracking_point *t = TRACKING_AT(b, k);
            if (!t)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* Its paragraph searched, so it is kept. */
            }
            widest = t->cluster.natural_advance > widest ? t->cluster.natural_advance : widest;
        }
        const litryn_layout_unit shrink =
            (k < end ? SPACE_AT(b, k)->shrink_before : at_end->shrink_after) -
            at_first->shrink_before;
        const litryn_layout_unit runs_begun =
            (litryn_layout_unit)((k < end ? at.run : p->first_run + p->run_count - 1) + 1 -
                                 p->first_run);
        value[k - first] =
            dead_scaled(width, ppm) - shrink - runs_begun * (DEAD_ROUNDING + EXPANSION_JOIN_MARGIN);
    }
    litryn_layout_unit *least = f->dead_least.data;
    least[end - first] = value[end - first];
    for (size_t k = end - first; k > 0; --k)
    {
        least[k - 1] = value[k - 1] < least[k] ? value[k - 1] : least[k];
    }
    f->dead_first = first;
    f->dead_widest = widest;
    f->dead_usable = true;
    return LITRYN_OK;
}

/* A base end: a shape-safe soft base break or the paragraph's end, whose line ends with an original
 * cluster and holds no patch, so the dead-start bound covers it (dead_start). */
static bool dead_end(const builder *b, const candidate *c)
{
    if (c->authored || c->line.source != LITRYN_LINE_PLAN_BASE_OPPORTUNITY)
    {
        return false;
    }
    if (c->line.end == LITRYN_LINEFLOW_PARAGRAPH_END)
    {
        return true;
    }
    return !c->mandatory && c->line.end == LITRYN_LINEFLOW_SOFT_WRAP &&
           litryn_optimizer_opportunity(b, c).safety == LITRYN_LINEBREAK_SHAPE_SAFE;
}

/* An end the pass admits no line to: an automatic hyphenation break in a pass without hyphenation
 * (litryn_optimizer_hyphen_barred). */
static bool dead_closed(const builder *b, const candidate *c)
{
    return b->hyphen_free && !c->mandatory &&
           c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
}

/* Whether a group retiring at candidate c (active_group.retiring), whose midpoint m = c no line
 * reached, has a line to no later base end (dead_end) in a pass that refuses an overfull line
 * (PARAGRAPH_OPTIMIZATION "Dead starts"); *bound, by how much each overflows at least. Let W be
 * the line from a state i of the group to a later base end d, A its head from i to m. A overflowed:
 * o(A) = c(A) - t(A) >= retiring_overflow > 0, c a compressed width and t a target, the measure
 * plus e(X), the allowances line X counts. W holds A, then the clusters from x, the first after
 * m's visible end (its suppressed suffix among them, now set inside W), up to d's visible end
 * e: c(W) >= c(A) + C(x, e), where C(x, e), the clusters' width less their word spacing shrink and
 * glyph scaling, is at least H(e) - H(x) - DEAD_ROUNDING - EXPANSION_JOIN_MARGIN (dead_bound):
 * their width is the prefixes' difference within one unit, scaling takes at most its largest
 * certified share, rounded up, and each run begun, and the join at x, costs at most one join
 * margin and its rounding. A and W share their start and their measure (width retirement's
 * route), so e(W) - e(A) is at most W's allowance at its end cluster ("Width retirement"), which
 * is at most that cluster's natural advance, at most dead_widest. e is at least x, so H(e) is at
 * least the least of H from x on, and
 *   o(W) >= retiring_overflow + least(x) - H(x) - DEAD_ROUNDING - EXPANSION_JOIN_MARGIN - widest,
 * whatever d: H need not grow with e. Where that is at least RETIREMENT_MARGIN, the pass refuses
 * every such W. A last line is no shorter: it takes no shrink, and its target holds what A's does
 * at its start. A line to any other end (a patch, a reshaped or a forced end) is composed. */
static litryn_result dead_start(builder *b, const candidate *c, const active_group *g, bool *out,
                                litryn_layout_unit *bound)
{
    *out = false;
    TRY(dead_bound(b, c->line.paragraph));
    const litryn_optimizer_fast_index *f = b->fast;
    const size_t x = litryn_flow_cluster_lower(f->flow, c->line.visible_end);
    if (!f->dead_usable || x < f->dead_first || x - f->dead_first >= f->dead_least.length)
    {
        return LITRYN_OK;
    }
    const litryn_layout_unit *value = f->dead_value.data;
    const litryn_layout_unit *least = f->dead_least.data;
    const litryn_layout_unit most = INT64_MAX / 4;
    const litryn_layout_unit over =
        g->retiring_overflow < (litryn_u64)most ? (litryn_layout_unit)g->retiring_overflow : most;
    *bound = over + least[x - f->dead_first] - value[x - f->dead_first] - DEAD_ROUNDING -
             EXPANSION_JOIN_MARGIN - f->dead_widest;
    *out = *bound >= RETIREMENT_MARGIN;
    return LITRYN_OK;
}

/* Retirement oracle (litryn_paragraph_interactive_options.retirement_oracle). A line's compressed
 * width as fit-first overflow sees it: less every capacity on a nonempty justified soft line (and
 * last line, under `full-justify`), its width alone on any other (paragraph_score.c). */
static litryn_layout_unit oracle_compressed(const builder *b, const evaluated *e)
{
    const litryn_justification_line *f = &e->facts[0];
    if (!adjusted(b, &e->lines[0]) || b->request->start_aligned || !e->lines[0].display_length)
    {
        return f->effective_natural_advance;
    }
    litryn_layout_unit c = f->effective_natural_advance - f->total_shrink;
    c -= b->request->expansion_policy ? e->expansion[0].shrink : 0;
    return c - (b->request->tracking_policy ? e->tracking[0].shrink : 0);
}

/* One line composed exactly, from start to candidate ci after prefix; *ok false where the search
 * would not compose it or it is refused, two records or anything but OK. */
static litryn_result oracle_line(builder *b, size_t ci, size_t start,
                                 const litryn_compose_prefix *prefix, size_t lines, evaluated *e,
                                 bool *ok)
{
    const candidate *c = &((const candidate *)b->candidates.data)[ci];
    *e = (evaluated){0};
    *ok = false;
    if ((prefix && litryn_compose_prefix_end(prefix) > c->line.visible_end) ||
        (c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION && c->line.word_start < start))
    {
        return LITRYN_OK;
    }
    b->search_measure = lines ? b->body_measure : b->first_measure;
    b->following_measure = b->body_measure;
    const litryn_result status = litryn_optimizer_evaluate(b, c, start, prefix, lines, e);
    if (status == LITRYN_ERROR_OUT_OF_MEMORY)
    {
        return status;
    }
    *ok = status == LITRYN_OK && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY &&
          e->usable && e->count == 1;
    b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_READY;
    if (!*ok)
    {
        litryn_compose_prefix_destroy(status == LITRYN_OK ? e->composed.prefix : NULL);
        e->composed.prefix = NULL;
    }
    return LITRYN_OK;
}

/* A line's fit-first overflow: its compressed width past its target (with what protrusion adds). */
static litryn_layout_unit oracle_overflow(const builder *b, const evaluated *e)
{
    const litryn_layout_unit over = oracle_compressed(b, e) - e->facts[0].target_advance;
    return over > 0 ? over : 0;
}

/* With the retirement oracle, a parked group's lines to base end ci, which the search does not
 * compose (dead_start), composed exactly: each must overflow by at least parked_bound. */
static litryn_result dead_oracle(builder *b, size_t ci, const active_group *g)
{
    if (!b->options.retirement_oracle)
    {
        return LITRYN_OK;
    }
    const litryn_layout_unit search = b->search_measure;
    const litryn_layout_unit following = b->following_measure;
    for (size_t j = g->first; j < g->first + g->count; ++j)
    {
        const state *s = &((const state *)b->states.data)[j];
        evaluated e;
        bool ok = false;
        TRY(oracle_line(b, ci, g->byte, s->prefix, s->lines, &e, &ok));
        if (ok)
        {
            ++b->report.interactive.retirement_oracle_checks;
            b->report.interactive.retirement_oracle_failures +=
                oracle_overflow(b, &e) < g->parked_bound;
            litryn_compose_prefix_destroy(e.composed.prefix);
        }
    }
    b->search_measure = search;
    b->following_measure = following;
    return LITRYN_OK;
}

/* The exchange through midpoint candidate mi from a state at start (its prefix and lines) to
 * destination di: the joined line's compressed width less its parts', exactly; what protrusion
 * adds to the joined line's target beyond the head's (*hang); and whether the parts' overflows
 * exceed the joined line's by more than rounding (*split). */
static litryn_result oracle_exchange(builder *b, size_t start, const litryn_compose_prefix *prefix,
                                     size_t lines, size_t mi, size_t di, bool *ok,
                                     litryn_layout_unit *gain, litryn_layout_unit *tail,
                                     litryn_layout_unit *hang, bool *split)
{
    const size_t middle = ((const candidate *)b->candidates.data)[mi].line.consumed_boundary;
    evaluated head;
    evaluated rest;
    evaluated joined = {0};
    bool a = false;
    bool r = false;
    bool j = false;
    TRY(oracle_line(b, mi, start, prefix, lines, &head, &a));
    litryn_result status = LITRYN_OK;
    if (a)
    {
        status = oracle_line(b, di, middle, head.composed.prefix, lines + 1, &rest, &r);
        if (status == LITRYN_OK)
        {
            status = oracle_line(b, di, start, prefix, lines, &joined, &j);
        }
    }
    *ok = a && r && j;
    if (*ok)
    {
        *tail = oracle_compressed(b, &rest);
        *gain = oracle_compressed(b, &joined) - oracle_compressed(b, &head) - *tail;
        *hang = joined.facts[0].target_advance - head.facts[0].target_advance;
        *split =
            oracle_overflow(b, &head) + oracle_overflow(b, &rest) > oracle_overflow(b, &joined) + 1;
    }
    litryn_compose_prefix_destroy(head.composed.prefix);
    litryn_compose_prefix_destroy(a ? rest.composed.prefix : NULL);
    litryn_compose_prefix_destroy(joined.composed.prefix);
    return status;
}

/* Runs the oracle with the search's report and measures untouched but its counters. */
typedef struct oracle_saved
{
    litryn_paragraph_optimizer_report report;
    litryn_layout_unit search_measure, following_measure;
} oracle_saved;

static void oracle_enter(const builder *b, oracle_saved *saved)
{
    saved->report = b->report;
    saved->search_measure = b->search_measure;
    saved->following_measure = b->following_measure;
}

static void oracle_leave(builder *b, const oracle_saved *saved, size_t checks, size_t failures,
                         size_t overstated, size_t patches)
{
    b->report = saved->report;
    b->report.interactive.retirement_oracle_patches += patches;
    b->report.interactive.retirement_oracle_checks += checks;
    b->report.interactive.retirement_oracle_failures += failures;
    b->report.interactive.retirement_oracle_overstated += overstated;
    b->search_measure = saved->search_measure;
    b->following_measure = saved->following_measure;
}

/* A fast line (from the index or a compact prefix, in edge) composed exactly: the facts its
 * overflow and score read are the same, its protrusion's allowances and target among them. */
static litryn_result oracle_facts(builder *b, size_t ci, size_t start,
                                  const litryn_compose_prefix *prefix, size_t lines,
                                  const evaluated *edge)
{
    oracle_saved saved;
    oracle_enter(b, &saved);
    evaluated exact;
    bool ok = false;
    const litryn_result status = oracle_line(b, ci, start, prefix, lines, &exact, &ok);
    const litryn_justification_line *f = &edge->facts[0];
    const litryn_justification_line *e = &exact.facts[0];
    const litryn_paragraph_optimizer_request *q = b->request;
    const bool differs =
        ok &&
        (f->effective_natural_advance != e->effective_natural_advance ||
         f->total_shrink != e->total_shrink || f->total_stretch != e->total_stretch ||
         (q->expansion_policy && (edge->expansion[0].shrink != exact.expansion[0].shrink ||
                                  edge->expansion[0].stretch != exact.expansion[0].stretch)) ||
         (q->tracking_policy && (edge->tracking[0].shrink != exact.tracking[0].shrink ||
                                 edge->tracking[0].stretch != exact.tracking[0].stretch)) ||
         (q->fitting &&
          (f->optical_left != e->optical_left || f->optical_right != e->optical_right ||
           f->target_advance != e->target_advance)));
    litryn_compose_prefix_destroy(exact.composed.prefix);
    oracle_leave(b, &saved, 0, 0, 0, 0);
    b->report.interactive.retirement_oracle_fast_lines += ok;
    b->report.interactive.retirement_oracle_mismatches += differs;
    return status;
}

/* A discharge at di by the midpoint group at mi, for a group retired there (start and state j),
 * composed exactly: the retired line's overflow there exceeds the split's, and neither the
 * discharge's estimate nor, where the line from the midpoint is indexed (fast), the midpoint's
 * (joined) is more than what it stands for. A line from the midpoint starting inside a LEFT patch
 * is reshaped, so the indexed widths the midpoint reads do not add up there: its discharge
 * composes it exactly instead. */
static litryn_result oracle_discharge(builder *b, size_t j, size_t start, size_t mi, size_t di,
                                      bool fast, litryn_layout_unit estimate,
                                      litryn_layout_unit joined)
{
    const state *s = &((const state *)b->states.data)[j];
    oracle_saved saved;
    oracle_enter(b, &saved);
    bool ok = false, split = false;
    litryn_layout_unit gain = 0;
    litryn_layout_unit tail = 0;
    litryn_layout_unit hang = 0;
    const litryn_result status =
        oracle_exchange(b, start, s->prefix, s->lines, mi, di, &ok, &gain, &tail, &hang, &split);
    /* A fast discharge holds the material of a line from the midpoint (its estimate), and the
     * midpoint the exchange; a patch's line fits, so its longer line must be strictly wider than
     * the retired one (its estimate, the difference). Either is less what protrusion lets the
     * longer line hang beyond the head. Parts measured apart sum to within one unit of the whole
     * in real faces (RETIREMENT_MARGIN), so a failure or an overstated estimate is one by more
     * than that; the split's overflows must not exceed the retired line's. */
    const litryn_layout_unit wider = gain + tail;
    oracle_leave(b, &saved, ok,
                 ok && (split || (fast ? gain < -1 || tail - hang <= 0 : wider - hang <= 0)),
                 ok && (fast ? estimate > tail - hang + 1 || joined > gain + 1
                             : estimate > wider - hang + 1),
                 ok && !fast);
    return status;
}

/* Separate active-group traversal; source groups are retained in creation order.
 * An overfull edge to a retirement midpoint retires that predecessor group for every
 * later destination. Each still-active midpoint's own edge discharges the exchange
 * at that destination; an edge that cannot do so restarts the segment with complete
 * traversal. A restart keeps all prepared boundaries.
 * A complete mandatory-segment score permits strict nonnegative-score pruning
 * only at its endpoint. */
/* litryn_optimizer_zone_start's line from `previous` at byte, evaluated as this route evaluates
 * any line, deciding whether candidate ci's hyphen is barred. A midpoint group's edge it bars
 * needs no discharge: the hyphen's word then starts past the midpoint m, so the retired group's
 * line to the word's start runs on over m, at least its overfull compressed width, and leaves less
 * than nothing empty: the hyphen is barred from the retired group too (PARAGRAPH_OPTIMIZATION). */
static litryn_result zone_barred(builder *b, size_t ci, size_t byte, size_t start,
                                 const state *previous, bool *barred)
{
    *barred = false;
    const size_t s = litryn_optimizer_zone_start(b, ci, byte);
    if (s == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    candidate *before = &((candidate *)b->candidates.data)[s];
    if (previous->prefix && litryn_compose_prefix_end(previous->prefix) > before->line.visible_end)
    {
        return LITRYN_OK; /* The line before reaches no break at the word: none to measure. */
    }
    evaluated e = {0};
    b->search_measure = previous->lines ? b->body_measure : b->first_measure;
    b->following_measure = b->body_measure;
    litryn_result status = litryn_optimizer_fast_edge(b, before, byte, start, previous->prefix, &e);
    if (status == LITRYN_OK && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY && !e.fast)
    {
        status = litryn_optimizer_evaluate(b, before, byte, previous->prefix, previous->lines, &e);
    }
    *barred = status == LITRYN_OK && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY &&
              litryn_optimizer_zone_bars(b, &e);
    litryn_compose_prefix_destroy(e.composed.prefix);
    return status;
}

/* PARAGRAPH_OPTIMIZATION "Resumed search". The predecessor of a state the search loaded from a kept
 * frontier that the frontier does not hold. */
#define OUTSIDE (SIZE_MAX - 1)

/* Whether state s has the line it ends (the root ends none). A loaded state has it only where the
 * kept selection does, whether or not the frontier holds its predecessor: a selection reaching one
 * without takes its line from a graft, or resumes from further back. */
static bool line_held(const state *s)
{
    return s->record_count != 0;
}

/* A kept state's prefix, which its search composed with the edge it ends and the kept search did
 * not keep: that edge composed again from the candidate its line starts at, after `lines` lines,
 * from its predecessor's prefix `prior` (loaded before it, or NULL), exactly unless it was a
 * prepared boundary's. */
static litryn_result kept_prefix(builder *b, size_t start, state *s, size_t from, size_t lines,
                                 litryn_compose_prefix *prior, bool prepared)
{
    candidate *candidates = b->candidates.data;
    const size_t byte = from == SIZE_MAX ? start : candidates[from].line.consumed_boundary;
    b->search_measure = lines ? b->body_measure : b->first_measure;
    b->following_measure = b->body_measure;
    evaluated edge = {0};
    litryn_result status = prepared ? litryn_optimizer_fast_edge(b, &candidates[s->candidate], byte,
                                                                 start, prior, &edge)
                                    : LITRYN_OK;
    if (status == LITRYN_OK && b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        litryn_compose_prefix_destroy(edge.composed.prefix);
        return LITRYN_OK;
    }
    if (status == LITRYN_OK && !edge.fast)
    {
        status = litryn_optimizer_evaluate(b, &candidates[s->candidate], byte, prior, lines, &edge);
    }
    if (status != LITRYN_OK || !edge.composed.prefix)
    {
        litryn_compose_prefix_destroy(edge.composed.prefix);
        return status != LITRYN_OK ? status : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->prefix = edge.composed.prefix;
    return LITRYN_OK;
}

/* A kept selection's state as this search has it: its step moved by `z` and its lines its plan's
 * lines, read from plan `plan` (the line count `base` its first's) and moved too. */
static litryn_result kept_state_of(builder *b, const litryn_optimizer_resumption *x, size_t plan,
                                   const litryn_optimizer_kept_step *step,
                                   const litryn_optimizer_resume_shift *z, size_t predecessor,
                                   state *out)
{
    const candidate *candidates = b->candidates.data;
    const size_t at = step->candidate + z->candidates;
    const size_t start = x->start;
    if (at >= b->candidates.length || step->lines < step->record_count + x->base)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool floor = step->use & LITRYN_KEPT_SPLICE_FLOOR;
    const bool fast = step->flags & LITRYN_KEPT_FAST;
    state s = {.predecessor = predecessor,
               .candidate = at,
               .automatic = step->automatic + z->automatic,
               .discretionaries = step->discretionaries + z->discretionaries,
               .lines = step->lines + z->lines,
               .fitness = (litryn_paragraph_fitness)step->fitness,
               .discretionary = step->flags & LITRYN_KEPT_DISCRETIONARY,
               .hyphens = step->hyphens,
               .retired = step->flags & LITRYN_KEPT_RETIRED,
               .tolerance = (litryn_paragraph_tolerance)step->tolerance,
               .record_count = step->record_count,
               .fast_records = fast,
               .expansion_range = {fast ? step->expansion_range.start + z->bytes + start : 0,
                                   fast ? step->expansion_range.end + z->bytes + start : 0},
               .prepared_use = {.incoming_prefix = step->use & LITRYN_KEPT_INCOMING_PREFIX,
                                .has_left_splice_floor = floor,
                                .left_splice_floor =
                                    floor ? step->left_splice_floor + z->bytes + start : 0},
               .prepare_selected = step->flags & LITRYN_KEPT_PREPARED};
    const size_t first = step->lines - x->base - step->record_count;
    for (size_t k = 0; k < step->record_count; ++k)
    {
        litryn_paragraph_optimizer_line l;
        litryn_paragraph_expansion_line e = {0};
        litryn_paragraph_tracking_line t = {0};
        if (!litryn_optimizer_reuse_plan_line(b, plan, first + k, &l, &e, &t))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Its break is this search's candidate's; its places the plan's, moved. */
        litryn_line_plan_line selected = candidates[at].line;
        selected.logical_start = l.selected.logical_start + z->bytes + start;
        selected.visible_end = l.selected.visible_end + z->bytes + start;
        selected.consumed_boundary = l.selected.consumed_boundary + z->bytes + start;
        selected.end = l.selected.end;
        selected.continuation = l.selected.continuation;
        selected.measure = l.selected.measure;
        l.selected = selected;
        l.cumulative_overflow += z->overflow;
        litryn_u32 parts = l.cumulative_demerit_parts + z->parts;
        litryn_u64 carry = 0;
        if (parts >= LITRYN_PARAGRAPH_DEMERIT_PARTS)
        {
            parts -= LITRYN_PARAGRAPH_DEMERIT_PARTS;
            carry = 1;
        }
        l.cumulative_demerits += z->score + carry;
        l.cumulative_demerit_parts = parts;
        l.flow = (litryn_paragraph_flow_line){0};
        l.origin = (litryn_line_origin){0};
        e.line = t.line = 0;
        s.records[k] = l;
        s.expansion_records[k] = e;
        s.tracking_records[k] = t;
        s.score = l.cumulative_demerits;
        s.parts = l.cumulative_demerit_parts;
        s.overflow = l.cumulative_overflow;
    }
    *out = s;
    return LITRYN_OK;
}

/* Loads the head's checkpoint x->head_entry: the root, the head's selection before it (from
 * state 1, each with its lines) and its frontier, whose states take their prefixes again; the
 * frontier's state the selection crosses the checkpoint from is the selection's, with its line; the
 * others have none (line_held), and follow their predecessor where the frontier holds it
 * (OUTSIDE where not). */
static litryn_result load_head(builder *b, litryn_optimizer_resumption *x, const state *root,
                               size_t *reached, size_t *retired_start, bool *retired_any)
{
    const litryn_optimizer_resume *r = x->head;
    litryn_optimizer_kept_frontier f;
    litryn_optimizer_resume_checkpoint(r, x->head_entry, &f);
    const size_t start = x->start;
    TRY(litryn_vector_append(&b->states, root, 1));
    candidate *candidates = b->candidates.data;
    for (size_t k = 0; k < f.candidate && k < b->candidates.length; ++k)
    {
        candidates[k].first_state = candidates[k].state_count = 0;
    }
    const litryn_optimizer_resume_shift none = {0};
    size_t entry = 0;
    size_t index = 0;
    size_t previous = 0;
    litryn_optimizer_kept_step step;
    x->prefix = 0;
    x->prefix_at = b->states.length;
    while (litryn_optimizer_resume_next_step(r, &entry, &index, &step) &&
           step.candidate < f.candidate)
    {
        state s;
        TRY(kept_state_of(b, x, x->head_plan, &step, &none, previous, &s));
        TRY(litryn_vector_append(&b->states, &s, 1));
        previous = b->states.length - 1;
        ++x->prefix;
    }
    x->loaded = b->states.length;
    litryn_vector_clear(&x->frontier);
    /* A frontier state's place among the states: the root's, or the loaded ones' in order. */
    const bool rooted =
        f.group_count && litryn_optimizer_kept_group_at(&f, 0).candidate == SIZE_MAX;
    x->crossed = f.crossing >= f.state_count ? SIZE_MAX
                 : rooted && f.crossing == 0 ? 0
                                             : x->loaded + f.crossing - rooted;
    /* The selection's states among the frontier's: the one it crosses the checkpoint from, and
     * back from it each one's predecessor that is there too (where its prefix began), each with
     * the state made for it. */
    litryn_vector *copies = &x->path;
    litryn_vector_clear(copies);
    TRY(litryn_vector_reserve_exact(copies, f.state_count ? f.state_count : 1));
    size_t *copy = copies->data;
    for (size_t i = 0; i < f.state_count; ++i)
    {
        copy[i] = SIZE_MAX;
    }
    copies->length = f.state_count;
    for (size_t p = f.crossing, n = previous; x->prefix && p < f.state_count && n;)
    {
        const litryn_optimizer_kept_state ks = litryn_optimizer_kept_state_at(&f, p);
        const state *made = &((const state *)b->states.data)[n];
        if (made->lines != ks.lines || made->score != ks.score || made->parts != ks.parts)
        {
            break;
        }
        copy[p] = n;
        if (!(ks.flags & LITRYN_KEPT_FROM_PREFIX) || ks.prior >= p || made->predecessor == 0)
        {
            break;
        }
        p = ks.prior;
        n = made->predecessor;
    }
    size_t k = 0;
    for (size_t g = 0; g < f.group_count; ++g)
    {
        const litryn_optimizer_kept_group kg = litryn_optimizer_kept_group_at(&f, g);
        if (kg.candidate == SIZE_MAX)
        {
            /* The paragraph's start: the root. */
            if (kg.count != 1 || g != 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const active_group group = {.byte = start, .count = 1, .best_lines = root->lines};
            TRY(litryn_vector_append(&b->fast->active, &group, 1));
            ++k;
            continue;
        }
        if (kg.candidate >= f.candidate)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        candidate *c = &((candidate *)b->candidates.data)[kg.candidate];
        c->first_state = b->states.length;
        c->state_count = kg.count;
        for (size_t i = 0; i < kg.count; ++i, ++k)
        {
            const litryn_optimizer_kept_state ks = litryn_optimizer_kept_state_at(&f, k);
            TRY(litryn_vector_append(&x->frontier, &ks, 1));
            state s;
            const bool follows = ks.flags & LITRYN_KEPT_FROM_PREFIX && ks.prior < k;
            if (copy[k] != SIZE_MAX)
            {
                s = ((const state *)b->states.data)[copy[k]];
                s.predecessor = follows ? x->loaded + ks.prior - rooted : s.predecessor;
            }
            else
            {
                s = (state){.predecessor = follows ? x->loaded + ks.prior - rooted : OUTSIDE,
                            .candidate = kg.candidate,
                            .score = ks.score,
                            .parts = ks.parts,
                            .overflow = ks.overflow,
                            .automatic = ks.automatic,
                            .discretionaries = ks.discretionaries,
                            .lines = ks.lines,
                            .fitness = (litryn_paragraph_fitness)ks.fitness,
                            .discretionary = ks.flags & LITRYN_KEPT_DISCRETIONARY,
                            .hyphens = ks.hyphens,
                            .retired = ks.flags & LITRYN_KEPT_RETIRED};
            }
            if (s.candidate != kg.candidate || s.lines != ks.lines || s.score != ks.score)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (s.prefix)
            {
                /* The selection's state holds it already. */
                TRY(litryn_compose_prefix_retain(s.prefix));
            }
            else if (ks.flags & LITRYN_KEPT_PREFIX)
            {
                const size_t set = ks.flags & LITRYN_KEPT_TWO_LINES ? 2 : 1;
                if (ks.lines < set)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                state *prior = NULL;
                if (ks.flags & LITRYN_KEPT_FROM_PREFIX)
                {
                    if (ks.prior >= k || (rooted && !ks.prior))
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    prior = &((state *)b->states.data)[x->loaded + ks.prior - rooted];
                }
                TRY(kept_prefix(b, start, &s, ks.from, ks.lines - set, prior ? prior->prefix : NULL,
                                ks.flags & LITRYN_KEPT_PREPARED));
                if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                {
                    litryn_compose_prefix_destroy(s.prefix);
                    return LITRYN_OK;
                }
            }
            const litryn_result status = litryn_vector_append(&b->states, &s, 1);
            if (status != LITRYN_OK)
            {
                litryn_compose_prefix_destroy(s.prefix);
                return status;
            }
        }
        c = &((candidate *)b->candidates.data)[kg.candidate];
        litryn_optimizer_line_window_mark(b, c);
        active_group group = {.byte = c->line.consumed_boundary,
                              .first = c->first_state,
                              .count = c->state_count,
                              .midpoint = kg.midpoint,
                              .best_lines = c->best_lines};
        group = frontier(b, group);
        TRY(litryn_vector_append(&b->fast->active, &group, 1));
    }
    x->loaded_count = b->states.length - x->loaded;
    *reached = f.reached;
    *retired_any = f.retired_start != LITRYN_KEPT_BEFORE;
    *retired_start = *retired_any ? f.retired_start + start : 0;
    b->report.interactive.resumed_states += x->prefix + x->loaded_count;
    return LITRYN_OK;
}

/* Keeps the frontier before candidate ci (litryn_optimizer_resume_mark): each open start and its
 * states, those loaded as the head keeps them. */
/* State n's place among the states of the open starts before group `below` (UINT32_MAX: not
 * there). */
static litryn_u32 prior_of(const builder *b, size_t n, size_t below)
{
    const active_group *groups = b->fast->active.data;
    size_t at = 0;
    for (size_t g = 0; g < below; ++g)
    {
        if (n >= groups[g].first && n - groups[g].first < groups[g].count)
        {
            return at + (n - groups[g].first) < UINT32_MAX
                       ? (litryn_u32)(at + (n - groups[g].first))
                       : UINT32_MAX;
        }
        at += groups[g].count;
    }
    return UINT32_MAX;
}

/* Whether the prefix a line ended with is composed only from its predecessor's: the patch the line
 * began with reaches the patch it ends with, or parts a cluster of the text (a ligature broken by a
 * hyphen), where no line begins without it. Else the line's end is composed alike without it. */
static bool reads_prior(const builder *b, const litryn_compose_prefix *prior,
                        const litryn_compose_prefix *prefix)
{
    if (!prior)
    {
        return false;
    }
    litryn_compose_prefix_facts in;
    litryn_compose_prefix_facts out;
    litryn_compose_prefix_get_facts(prior, &in);
    litryn_compose_prefix_get_facts(prefix, &out);
    return in.logical_end > out.logical_start ||
           !litryn_flow_cluster_boundary(b->fast->flow, in.logical_start);
}

static litryn_result mark_frontier(builder *b, litryn_optimizer_resumption *x, size_t ci,
                                   size_t reached, size_t retired_start)
{
    const active_group *groups = b->fast->active.data;
    const size_t group_count = b->fast->active.length;
    const litryn_optimizer_kept_state *loaded = x->frontier.data;
    size_t count = 0;
    for (size_t g = 0; g < group_count; ++g)
    {
        const state *states = b->states.data;
        const active_group *group = &groups[g];
        const litryn_optimizer_kept_group kg = {.candidate = states[group->first].candidate,
                                                .count = group->count,
                                                .midpoint = group->midpoint};
        TRY(litryn_vector_append(&x->groups, &kg, 1));
        for (size_t i = group->first; i < group->first + group->count; ++i, ++count)
        {
            TRY(litryn_vector_append(&x->live, &i, 1));
            const state *s = &states[i];
            if (i >= x->loaded && i < x->loaded + x->loaded_count)
            {
                litryn_optimizer_kept_state k = loaded[i - x->loaded];
                k.prior =
                    k.flags & LITRYN_KEPT_FROM_PREFIX ? prior_of(b, s->predecessor, g) : UINT32_MAX;
                TRY(litryn_vector_append(&x->states, &k, 1));
                continue;
            }
            const state *p = s->predecessor < b->states.length ? &states[s->predecessor] : NULL;
            unsigned char flags =
                (unsigned char)((s->discretionary ? LITRYN_KEPT_DISCRETIONARY : 0) |
                                (s->retired ? LITRYN_KEPT_RETIRED : 0));
            size_t from = SIZE_MAX;
            if (s->prefix)
            {
                if (!p)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                litryn_compose_prefix_facts made;
                litryn_compose_prefix_get_facts(s->prefix, &made);
                flags |=
                    (unsigned char)(LITRYN_KEPT_PREFIX |
                                    (reads_prior(b, p->prefix, s->prefix) ? LITRYN_KEPT_FROM_PREFIX
                                                                          : 0) |
                                    (s->lines - p->lines == 2 ? LITRYN_KEPT_TWO_LINES : 0) |
                                    (made.origin == LITRYN_COMPOSE_PREFIX_PREPARED_DISCRETIONARY
                                         ? LITRYN_KEPT_PREPARED
                                         : 0));
                from = p->candidate;
            }
            const litryn_optimizer_kept_state k = {.score = s->score,
                                                   .overflow = s->overflow,
                                                   .automatic = s->automatic,
                                                   .discretionaries = s->discretionaries,
                                                   .lines = s->lines,
                                                   .from = from,
                                                   .parts = s->parts,
                                                   .hyphens = s->hyphens,
                                                   .prior = flags & LITRYN_KEPT_FROM_PREFIX
                                                                ? prior_of(b, s->predecessor, g)
                                                                : UINT32_MAX,
                                                   .fitness = (unsigned char)s->fitness,
                                                   .flags = flags};
            TRY(litryn_vector_append(&x->states, &k, 1));
        }
    }
    return litryn_optimizer_resume_mark(x, ci, reached, retired_start, group_count, count);
}

/* Converged at the tail's checkpoint x->converged: the tail's selection from there, moved by
 * x->offset, its first state following the live state the tail's selection crosses the
 * checkpoint from; its last, at candidate `last`, is the search's only end, taken
 * (litryn_optimizer_state.taken) for all of them. Where the tail's search reached no end, neither
 * does this one. */
static litryn_result take_suffix(builder *b, litryn_optimizer_resumption *x, size_t last)
{
    const litryn_optimizer_resume *t = x->tail;
    candidate *c = &((candidate *)b->candidates.data)[last];
    if (!litryn_optimizer_resume_selected(t))
    {
        /* The tail's search reached no end, and from a frontier this one's but for one offset
         * neither does this one. */
        c->first_state = b->states.length;
        c->state_count = 0;
        return LITRYN_OK;
    }
    litryn_optimizer_kept_frontier f;
    litryn_optimizer_resume_checkpoint(t, x->converged, &f);
    const litryn_optimizer_kept_mark *m =
        &((const litryn_optimizer_kept_mark *)x->marks.data)[x->marks.length - 1];
    const size_t previous = ((const size_t *)x->live.data)[m->state_at + f.crossing];
    litryn_optimizer_kept_step step;
    state s;
    if (!litryn_optimizer_resume_last_step(t, x->converged, &step) ||
        step.candidate + x->offset.candidates != last)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(kept_state_of(b, x, x->tail_plan, &step, &x->offset, previous, &s));
    if (s.lines <= ((const state *)b->states.data)[previous].lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s.taken = true;
    TRY(litryn_vector_append(&b->states, &s, 1));
    c->first_state = b->states.length - 1;
    c->state_count = 1;
    ++b->report.interactive.resumed_states;
    return LITRYN_OK;
}

/* The states of the tail's selection taken state s stands for before it, in order: set
 * (`into` NULL) or appended to `into`. */
static litryn_result taken_states(builder *b, const state *s, litryn_vector *into)
{
    const litryn_optimizer_resumption *x = &b->fast->resumption;
    if (!x->tail || x->converged == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t entry = x->converged;
    size_t index = 0;
    litryn_optimizer_kept_step step;
    while (litryn_optimizer_resume_next_step(x->tail, &entry, &index, &step) &&
           step.candidate + x->offset.candidates < s->candidate)
    {
        state k;
        TRY(kept_state_of(b, x, x->tail_plan, &step, &x->offset, SIZE_MAX, &k));
        if (into)
        {
            TRY(litryn_vector_append(into, &k, 1));
            continue;
        }
        TRY(litryn_optimizer_set_state(b, &k));
        b->report.interactive.taken_lines += k.record_count;
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_fast_take(builder *b, const state *s)
{
    return taken_states(b, s, NULL);
}

/* The line of a kept completion from state j to candidate ci (PARAGRAPH_OPTIMIZATION
 * "Least completions"), composed and admitted as the search admits it; the kept search admitted it
 * from the same state's slot over the same text, so its refusal is an error. */
static litryn_result completion_line(builder *b, size_t j, size_t ci, size_t start,
                                     size_t segment_end)
{
    candidate *candidates = b->candidates.data;
    candidate *c = &candidates[ci];
    const state *previous = &((const state *)b->states.data)[j];
    const size_t byte = previous->candidate == SIZE_MAX
                            ? start
                            : candidates[previous->candidate].line.consumed_boundary;
    ++b->report.work.edges;
    b->report.line_start = byte;
    b->report.boundary = c->line.consumed_boundary;
    const bool automatic = c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
    if (litryn_optimizer_hyphen_barred(b, c, previous) ||
        (previous->prefix && litryn_compose_prefix_end(previous->prefix) > c->line.visible_end) ||
        (automatic && (c->line.word_start < start || c->line.word_start > segment_end ||
                       c->line.word_length > segment_end - c->line.word_start)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->request->scoring.hyphenate_zone > 0)
    {
        bool zoned = false;
        TRY(zone_barred(b, ci, byte, start, previous, &zoned));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        if (zoned)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    evaluated edge = {0};
    b->search_measure = previous->lines ? b->body_measure : b->first_measure;
    b->following_measure = b->body_measure;
    litryn_result status = litryn_optimizer_fast_edge(b, c, byte, start, previous->prefix, &edge);
    if (status == LITRYN_OK && b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    if (status == LITRYN_OK && !edge.fast)
    {
        status = litryn_optimizer_evaluate(b, c, byte, previous->prefix, previous->lines, &edge);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (edge.fast && !edge.prepared && !edge.compact_prefix)
    {
        ++b->report.interactive.safe_edges;
    }
    else if (!edge.fast)
    {
        ++b->report.interactive.exact_edges;
    }
    state next = {.predecessor = j,
                  .candidate = ci,
                  .score = previous->score,
                  .parts = previous->parts,
                  .overflow = previous->overflow,
                  .automatic = previous->automatic,
                  .discretionaries = previous->discretionaries,
                  .lines = previous->lines,
                  .fitness = previous->fitness,
                  .discretionary = previous->discretionary,
                  .hyphens = previous->hyphens,
                  .prefix = edge.composed.prefix,
                  .record_count = edge.count,
                  .fast_records = edge.fast,
                  .expansion_range = edge.expansion_range,
                  .prepared = edge.prepared,
                  .prepared_use = edge.prepared_use};
    status = edge.usable ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    for (size_t k = 0; k < edge.count && k < 2 && status == LITRYN_OK; ++k)
    {
        status = litryn_optimizer_score_line(b, c, &edge.facts[k], &edge.lines[k],
                                             &edge.expansion[k], &edge.tracking[k], &next, k);
    }
    if (status == LITRYN_OK && !litryn_optimizer_tolerated(b, &next))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_optimizer_admit(b, c, &next);
    }
    litryn_compose_prefix_destroy(edge.composed.prefix);
    return status;
}

/* Converged at the tail's checkpoint x->converged by the kept completion of another state than
 * the one the tail's selection crosses from (PARAGRAPH_OPTIMIZATION "Least completions"): its lines
 * composed, one edge each, from that state to candidate `last`. */
static litryn_result take_completion(builder *b, litryn_optimizer_resumption *x, size_t last,
                                     size_t start, size_t segment_end)
{
    bool whole = false;
    TRY(litryn_optimizer_resume_completion(x, &whole));
    const litryn_optimizer_kept_mark *m =
        &((const litryn_optimizer_kept_mark *)x->marks.data)[x->marks.length - 1];
    if (!whole || x->completion >= m->state_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t previous = ((const size_t *)x->live.data)[m->state_at + x->completion];
    const size_t *chain = x->chain.data;
    for (size_t k = 0; k < x->chain.length; ++k)
    {
        const size_t ci = chain[k];
        candidate *c = &((candidate *)b->candidates.data)[ci];
        const size_t from = ((const state *)b->states.data)[previous].candidate;
        if (ci > last || (from != SIZE_MAX && ci <= from))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        c->first_state = b->states.length;
        c->state_count = 0;
        TRY(completion_line(b, previous, ci, start, segment_end));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        if (c->state_count != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous = c->first_state;
    }
    if (((const state *)b->states.data)[previous].candidate != last)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

/* The selection to its least end at candidate `last`, traced back into b->reverse. *held false, and
 * nothing traced, where it takes a loaded state whose line it does not hold, or crosses the
 * checkpoint it resumed at from another state than the head's selection does: the head's chunks
 * before the checkpoint, which this search shares, hold the head's. */
static litryn_result trace(builder *b, const litryn_optimizer_resumption *x, size_t last,
                           bool *held)
{
    *held = true;
    litryn_vector_clear(&b->reverse);
    const candidate *terminal = &((const candidate *)b->candidates.data)[last];
    if (!terminal->state_count)
    {
        return LITRYN_OK;
    }
    const state *states = b->states.data;
    size_t best = terminal->first_state;
    for (size_t i = best + 1; i < terminal->first_state + terminal->state_count; ++i)
    {
        if (litryn_optimizer_better(b, &states[i], &states[best]))
        {
            best = i;
        }
    }
    bool crossed = x->head_entry == SIZE_MAX;
    for (size_t i = best;; i = litryn_optimizer_itself(states, states[i].predecessor))
    {
        const bool crosses = !crossed && (i == 0 || states[i].candidate < x->candidate);
        if ((crosses && i != x->crossed) || (i != 0 && !line_held(&states[i])))
        {
            litryn_vector_clear(&b->reverse);
            *held = false;
            return LITRYN_OK;
        }
        crossed = crossed || crosses;
        if (i == 0)
        {
            return LITRYN_OK;
        }
        TRY(litryn_vector_append(&b->reverse, &i, 1));
    }
}

/* A graft's search at the frontier where the search it serves loaded x->graft_count states from
 * x->graft_at: where its own frontier is those states, each loaded one becomes its own, with its
 * line and predecessor, or, open where the graft began too, the one the graft loaded
 * (litryn_optimizer_state.again). The frontier kept at the graft's start becomes the search's
 * first. */
static litryn_result graft_onto(builder *b, litryn_optimizer_resumption *x)
{
    const active_group *groups = b->fast->active.data;
    state *states = b->states.data;
    bool same = true;
    size_t k = 0;
    for (size_t pass = 0; pass < 2 && same; ++pass)
    {
        k = 0;
        for (size_t g = 0; g < b->fast->active.length && same; ++g)
        {
            if (states[groups[g].first].candidate == SIZE_MAX)
            {
                continue; /* The paragraph's start is no loaded state. */
            }
            for (size_t i = groups[g].first; i < groups[g].first + groups[g].count; ++i, ++k)
            {
                state *loaded = &states[x->graft_at + k];
                const state *own = &states[i];
                if (pass == 0)
                {
                    same = k < x->graft_count && loaded->candidate == own->candidate &&
                           loaded->lines == own->lines && loaded->score == own->score &&
                           loaded->parts == own->parts && loaded->overflow == own->overflow;
                    if (!same)
                    {
                        break;
                    }
                }
                else
                {
                    litryn_compose_prefix *const prefix = loaded->prefix; /* Held for it. */
                    *loaded = *own;
                    loaded->prefix = prefix;
                    if (i >= x->loaded && i < x->loaded + x->loaded_count)
                    {
                        loaded->predecessor = i;
                        loaded->again = true;
                    }
                }
            }
        }
        same = same && k == x->graft_count;
    }
    x->grafted = same;
    if (same)
    {
        litryn_optimizer_resume_first_mark(x);
    }
    return LITRYN_OK;
}

static litryn_result search_segment(builder *b, size_t first, size_t last, size_t start,
                                    const state *summary,
                                    litryn_paragraph_optimizer_paragraph *paragraph, bool retire,
                                    bool line_window, litryn_optimizer_resumption *x, bool *restart)
{
    if (!x->grafting)
    {
        litryn_optimizer_clear_states(b);
    }
    litryn_vector_clear(&b->fast->active);
    if (x->keep && !x->grafting)
    {
        litryn_optimizer_resume_begin(x);
        x->searched = last + 1;
    }
    /* Without retirement a start is open while the window of lines holds it (PARAGRAPH_
     * OPTIMIZATION "Window of lines"): its best state within that many lines of the latest
     * reached break's. */
    size_t reached = summary->lines;
    size_t retired = 0;
    size_t retired_start = 0;
    bool retired_any = false; /* Whether a group retired: then retired_start is its byte. */
    active_group group = {0};
    size_t from = first;
    const state root = {.predecessor = SIZE_MAX,
                        .candidate = SIZE_MAX,
                        .score = summary->score,
                        .parts = summary->parts,
                        .overflow = summary->overflow,
                        .automatic = summary->automatic,
                        .discretionaries = summary->discretionaries,
                        .lines = summary->lines,
                        .fitness = LITRYN_PARAGRAPH_DECENT};
    ++b->report.work.states;
    if (first == 0 && x->keep && x->head && x->head_entry != SIZE_MAX)
    {
        TRY(load_head(b, x, &root, &reached, &retired_start, &retired_any));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        from = x->candidate;
    }
    else
    {
        if (!x->grafting)
        {
            TRY(litryn_vector_append(&b->states, &root, 1));
        }
        /* A graft's root is the search's, state 0. */
        group = (active_group){.byte = start, .first = 0, .count = 1, .best_lines = root.lines};
        TRY(litryn_vector_append(&b->fast->active, &group, 1));
    }
    candidate *candidates = b->candidates.data;
    size_t segment_end = candidates[last].line.visible_end;
    bool bounded = false;
    litryn_u64 bound = 0;
    litryn_u32 bound_parts = 0;
    litryn_u64 overflow_bound = 0;

    /* The retirement oracle's retired groups: their start, a state and the midpoint candidate. */
    struct
    {
        size_t byte, state, midpoint;
        litryn_layout_unit joined;
    } oracle_retired[64];

    size_t oracle_count = 0;
    size_t checked = last; /* The last end a parked group composes (dead_end), once known. */
    bool checked_known = false;
    for (size_t ci = from; ci <= last; ++ci)
    {
        size_t tail = SIZE_MAX;
        if (x->grafting)
        {
            if (ci == x->stop)
            {
                return graft_onto(b, x);
            }
            if (ci == from)
            {
                /* Kept with the selection's steps past it, before the search's own frontiers. */
                TRY(mark_frontier(b, x, ci, reached,
                                  retired_any ? retired_start - start : SIZE_MAX));
            }
        }
        else if (x->keep && litryn_optimizer_resume_due(x, ci, reached, &tail))
        {
            /* A checkpoint (PARAGRAPH_OPTIMIZATION "Resumed search"): where this frontier is the
             * tail's but for one offset, the rest of the search is the tail's. */
            TRY(mark_frontier(b, x, ci, reached, retired_any ? retired_start - start : SIZE_MAX));
            if (tail != SIZE_MAX && litryn_optimizer_resume_converges(b, x, ci, tail))
            {
                ++*(x->completion != SIZE_MAX ? &b->report.interactive.resume_completion_converged
                    : x->ahead_converged      ? &b->report.interactive.resume_ahead_converged
                                              : &b->report.interactive.resume_offset_converged);
                /* The tail's search restarted past here, and so does this one. */
                if (!litryn_optimizer_resume_selected(x->tail) &&
                    litryn_optimizer_resume_restarted(x->tail))
                {
                    *restart = true;
                    return LITRYN_OK;
                }
                return x->completion != SIZE_MAX ? take_completion(b, x, last, start, segment_end)
                                                 : take_suffix(b, x, last);
            }
            if (tail != SIZE_MAX && x->tied)
            {
                ++b->report.interactive.resume_ties;
            }
        }
        candidate *c = &candidates[ci];
        c->first_state = b->states.length;
        c->state_count = 0;
        const size_t logged_from = x->edges.length;
        active_group *groups = b->fast->active.data;
        const size_t active = b->fast->active.length;
        bool midpoint = false;
        const size_t retired_before = retired;
        const size_t retired_start_before = retired_start;
        const bool retired_any_before = retired_any;
        const size_t oracle_before = oracle_count;
        b->report.interactive.width_skipped_edges += retired;
        const bool base_end = dead_end(b, c);
        /* Parked groups after the others (dead_start): where no other line reaches a base end,
         * their lines there overflow and would retire them into the groups restored below, so
         * they compose none; where one does, they retire as any group. */
        for (size_t at = 0; at < 2 * active; ++at)
        {
            const size_t gi = at % active;
            if (groups[gi].parked != (at >= active))
            {
                continue;
            }
            group = groups[gi];
            if (group.parked && dead_closed(b, c))
            {
                continue; /* Every line here is refused. */
            }
            if (group.parked && base_end && !c->state_count)
            {
                TRY(dead_oracle(b, ci, &group));
                b->report.interactive.dead_skipped_edges += group.folded ? 1 : group.count;
                continue;
            }
            bool overfull = retire && ci != last;
            litryn_u64 group_overflow = UINT64_MAX; /* The least its overfull lines have. */
            litryn_layout_unit oracle_joined = 0;   /* The recorded state's midpoint estimate. */
            evaluated edge = {0};
            const litryn_compose_prefix *cached = NULL;
            bool have = false;
            /* The terminal endpoint retains its original bound-pruning order,
             * including which losing paths are inspected for arithmetic errors. */
            const bool folded = group.folded && ci != last;
            /* Its members share the future of the one expanded (frontier_folds). */
            for (size_t m = group.first; folded && x->logging && m < group.first + group.count; ++m)
            {
                TRY(litryn_optimizer_resume_alias(x, m, group.best));
            }
            for (size_t entry = 0; entry < (folded ? 1 : group.count); ++entry)
            {
                const size_t j = folded ? group.best : group.first + entry;
                /* Read in place: only admission below appends a state (and may move them). */
                const state *previous = &((const state *)b->states.data)[j];
                ++b->report.work.edges;
                b->report.line_start = group.byte;
                b->report.boundary = c->line.consumed_boundary;
                bool automatic = c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
                if (litryn_optimizer_hyphen_barred(b, c, previous) ||
                    (previous->prefix &&
                     litryn_compose_prefix_end(previous->prefix) > c->line.visible_end) ||
                    (automatic && (c->line.word_start < start || c->line.word_start > segment_end ||
                                   c->line.word_length > segment_end - c->line.word_start)))
                {
                    ++b->report.work.refused_edges;
                    overfull = false;
                    continue;
                }
                if (b->request->scoring.hyphenate_zone > 0)
                {
                    bool zoned = false;
                    const litryn_result zone =
                        zone_barred(b, ci, group.byte, start, previous, &zoned);
                    if (zone != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                    {
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        return zone;
                    }
                    if (zoned)
                    {
                        ++b->report.work.refused_edges;
                        overfull = false;
                        continue;
                    }
                }
                if (!have || !litryn_optimizer_same_evaluation_prefix(cached, previous->prefix,
                                                                      edge.compact_prefix))
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    edge = (evaluated){0};
                    /* A first indent (LANGUAGE §4) sets the measure of the one line from the
                     * paragraph's start, the root group's; every other line shares one. */
                    b->search_measure = previous->lines ? b->body_measure : b->first_measure;
                    b->following_measure = b->body_measure;
                    litryn_result status = litryn_optimizer_fast_edge(b, c, group.byte, start,
                                                                      previous->prefix, &edge);
                    if (status == LITRYN_OK &&
                        b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                    {
                        return LITRYN_OK;
                    }
                    if (status == LITRYN_OK && !edge.fast)
                    {
                        status = litryn_optimizer_evaluate(b, c, group.byte, previous->prefix,
                                                           previous->lines, &edge);
                    }
                    if (status != LITRYN_OK)
                    {
                        return status;
                    }
                    have = true;
                    cached = previous->prefix;
                    if (b->options.retirement_oracle && edge.fast && edge.usable && edge.count == 1)
                    {
                        status = oracle_facts(b, ci, group.byte, previous->prefix, previous->lines,
                                              &edge);
                        if (status != LITRYN_OK)
                        {
                            litryn_compose_prefix_destroy(edge.composed.prefix);
                            return status;
                        }
                    }
                }
                if (edge.fast && !edge.prepared && !edge.compact_prefix)
                {
                    ++b->report.interactive.safe_edges;
                }
                else if (!edge.fast)
                {
                    ++b->report.interactive.exact_edges;
                }
                bool discharged = !retire || !group.midpoint;
                if (!discharged)
                {
                    litryn_layout_unit estimate = 0;
                    litryn_result status = retirement_discharged(b, c, group.byte, retired_start,
                                                                 &edge, &discharged, &estimate);
                    for (size_t k = 0; status == LITRYN_OK && discharged &&
                                       b->options.retirement_oracle && k < oracle_count;
                         ++k)
                    {
                        if (candidates[oracle_retired[k].midpoint].line.consumed_boundary ==
                            group.byte)
                        {
                            status =
                                oracle_discharge(b, oracle_retired[k].state, oracle_retired[k].byte,
                                                 oracle_retired[k].midpoint, ci, edge.fast,
                                                 estimate, oracle_retired[k].joined);
                        }
                    }
                    if (status != LITRYN_OK ||
                        b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                    {
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        return status;
                    }
                }
                if (!discharged)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    ++b->report.interactive.width_restarts;
                    *restart = true;
                    if (!x->grafting)
                    {
                        x->searched = ci + 1;
                    }
                    return LITRYN_OK;
                }
                if (!edge.usable)
                {
                    ++b->report.work.refused_edges;
                    overfull = false;
                    continue;
                }
                /* The bound prunes scoring only after required policy inspection.
                 * Even a losing edge can return a fatal operational error. The bound is the best
                 * total this search reached at its end: as better() it compares only states
                 * descending from one frontier, never an absolute total from outside them. */
                if (ci == last && bounded &&
                    (previous->overflow > overflow_bound ||
                     (previous->overflow == overflow_bound &&
                      (previous->score > bound ||
                       (previous->score == bound && previous->parts > bound_parts)))))
                {
                    ++b->report.interactive.bound_prunes;
                    continue;
                }
                if (folded && group.guard)
                {
                    litryn_result guarded = LITRYN_OK;
                    ++b->report.work.edges;
                    state ceiling = {.score = group.score,
                                     .parts = group.parts,
                                     .overflow = group.overflow,
                                     .automatic = group.automatic,
                                     .discretionaries = group.discretionaries,
                                     .lines = group.lines};
                    for (size_t k = 0; k < edge.count && k < 2 && guarded == LITRYN_OK; ++k)
                    {
                        guarded = litryn_optimizer_score_line(b, c, &edge.facts[k], &edge.lines[k],
                                                              &edge.expansion[k], &edge.tracking[k],
                                                              &ceiling, k);
                    }
                    if (guarded != LITRYN_OK)
                    {
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        return guarded;
                    }
                    litryn_optimizer_resume_most(x, ceiling.score, ceiling.overflow);
                }
                state next = {.predecessor = j,
                              .candidate = ci,
                              .score = previous->score,
                              .parts = previous->parts,
                              .overflow = previous->overflow,
                              .automatic = previous->automatic,
                              .discretionaries = previous->discretionaries,
                              .lines = previous->lines,
                              .fitness = previous->fitness,
                              .discretionary = previous->discretionary,
                              .hyphens = previous->hyphens,
                              .prefix = edge.composed.prefix,
                              .record_count = edge.count,
                              .fast_records = edge.fast,
                              .expansion_range = edge.expansion_range,
                              .prepared = edge.prepared,
                              .prepared_use = edge.prepared_use};
                litryn_result status = LITRYN_OK;
                for (size_t k = 0; k < edge.count && k < 2 && status == LITRYN_OK; ++k)
                {
                    status = litryn_optimizer_score_line(b, c, &edge.facts[k], &edge.lines[k],
                                                         &edge.expansion[k], &edge.tracking[k],
                                                         &next, k);
                }
                overfull = overfull && status == LITRYN_OK && next.records[0].overflow != 0;
                if (overfull && next.records[0].overflow < group_overflow)
                {
                    group_overflow = next.records[0].overflow;
                }
                if (overfull)
                {
                    litryn_layout_unit estimate = 0;
                    status = retirement_midpoint(b, c, group.byte, &edge, &overfull, &estimate);
                    if (overfull && j == (group.folded ? group.best : group.first))
                    {
                        oracle_joined = estimate;
                    }
                }
                if (status == LITRYN_OK)
                {
                    /* The totals it scored, which a later search's offset must not overflow
                     * (litryn_optimizer_resume_converges). */
                    litryn_optimizer_resume_most(x, next.score, next.overflow);
                }
                if (status == LITRYN_OK && !litryn_optimizer_tolerated(b, &next))
                {
                    continue;
                }
                if (status == LITRYN_OK && x->logging)
                {
                    status = litryn_optimizer_resume_log(x, j, previous, &next);
                }
                if (status == LITRYN_OK)
                {
                    status = litryn_optimizer_admit(b, c, &next);
                }
                if (status == LITRYN_OK && x->logging)
                {
                    litryn_optimizer_resume_logged(x, b->admitted);
                }
                if (status != LITRYN_OK)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    return status;
                }
                /* A logging search finds every state's cost to go: no edge into the end is left
                 * uninspected (PARAGRAPH_OPTIMIZATION "Cost to go"). */
                if (ci == last && !x->logging &&
                    (!bounded || next.overflow < overflow_bound ||
                     (next.overflow == overflow_bound &&
                      (next.score < bound || (next.score == bound && next.parts < bound_parts)))))
                {
                    bounded = true;
                    bound = next.score;
                    bound_parts = next.parts;
                    overflow_bound = next.overflow;
                }
            }
            litryn_compose_prefix_destroy(edge.composed.prefix);
            if (overfull)
            {
                ++b->report.work.edges;
                ++b->report.interactive.width_retired_groups;
                ++retired;
                retired_start = group.byte;
                retired_any = true;
                midpoint = true;
                if (oracle_count < sizeof(oracle_retired) / sizeof(oracle_retired[0]))
                {
                    oracle_retired[oracle_count].byte = group.byte;
                    oracle_retired[oracle_count].state = group.folded ? group.best : group.first;
                    oracle_retired[oracle_count].joined = oracle_joined;
                    oracle_retired[oracle_count++].midpoint = ci;
                }
                groups[gi].retiring = true;
                groups[gi].retiring_overflow = group_overflow;
            }
        }
        /* A tolerance pass refuses the overfull line that retires a group, so a midpoint no
         * other line reaches has no state, nor any edge to discharge the exchange: the groups
         * it would retire stay (PARAGRAPH_OPTIMIZATION "Tolerance passes"). */
        const bool restored = midpoint && !c->state_count;
        if (restored)
        {
            ++b->report.interactive.width_unreached_midpoints;
            b->report.interactive.width_retired_groups -= retired - retired_before;
            retired = retired_before;
            retired_start = retired_start_before;
            retired_any = retired_any_before;
            oracle_count = oracle_before;
            midpoint = false;
        }
        TRY(litryn_optimizer_resume_slots(x, (const state *)b->states.data + c->first_state,
                                          c->state_count));
        litryn_optimizer_order_states(b, c);
        litryn_optimizer_resume_ordered(x, logged_from,
                                        (const state *)b->states.data + c->first_state,
                                        c->first_state, c->state_count);
        litryn_optimizer_line_window_mark(b, c);
        reached = c->state_count ? c->best_lines : reached;
        size_t kept = 0;
        for (size_t gi = 0; gi < active; ++gi)
        {
            if (line_window && !litryn_optimizer_line_window_open(groups[gi].best_lines, reached,
                                                                  LITRYN_OPTIMIZER_LINE_WINDOW))
            {
                ++b->report.interactive.line_window_closed_starts;
                continue;
            }
            /* In a pass refusing an overfull line, a group whose midpoint no line reached stays,
             * parked where every line from it to a later base end overflows (PARAGRAPH_OPTIMIZATION
             * "Dead starts"). */
            if (restored && groups[gi].retiring && !groups[gi].parked &&
                b->pass != LITRYN_OPTIMIZER_PASS_ANY)
            {
                TRY(dead_start(b, c, &groups[gi], &groups[gi].parked, &groups[gi].parked_bound));
                b->report.interactive.dead_starts += groups[gi].parked;
            }
            if (restored || !groups[gi].retiring)
            {
                groups[kept] = groups[gi];
                groups[kept++].retiring = false;
            }
        }
        b->fast->active.length = kept;
        bool open = c->state_count != 0;
        for (size_t gi = 0; !open && gi < kept; ++gi)
        {
            open = !groups[gi].parked;
        }
        if (!open && ci != last && !checked_known)
        {
            /* The last end the dead-start bound does not cover, that the pass admits lines to. */
            checked_known = true;
            for (checked = last; checked > ci && (dead_end(b, &candidates[checked]) ||
                                                  dead_closed(b, &candidates[checked]));
                 --checked)
            {
            }
        }
        if (!open && ci != last && checked <= ci)
        {
            /* No open start, no state, and every later end a base end no parked group reaches, or
             * one the pass admits no line to:
             * the pass ends failed here (PARAGRAPH_OPTIMIZATION "Dead starts"). */
            for (size_t j = ci + 1; j <= last; ++j)
            {
                candidates[j].first_state = b->states.length;
                candidates[j].state_count = 0;
                for (size_t gi = 0; gi < kept; ++gi)
                {
                    TRY(dead_oracle(b, j, &groups[gi]));
                }
            }
            ++b->report.interactive.dead_passes;
            return LITRYN_OK;
        }
        group = (active_group){.byte = c->line.consumed_boundary,
                               .first = c->first_state,
                               .count = c->state_count,
                               .midpoint = midpoint,
                               .best_lines = c->best_lines};
        if (group.count)
        {
            group = frontier(b, group);
            TRY(litryn_vector_append(&b->fast->active, &group, 1));
        }
        if (b->states.length > paragraph->peak_active_states)
        {
            paragraph->peak_active_states = b->states.length;
        }
    }
    return LITRYN_OK;
}

/* PARAGRAPH_OPTIMIZATION "Resumed search": the bytes a candidate's edges read reach no further. */
size_t litryn_optimizer_fast_reach(const builder *b, const candidate *c)
{
    const litryn_line_plan_line *l = &c->line;
    size_t far = l->visible_end > l->consumed_boundary ? l->visible_end : l->consumed_boundary;
    if (c->prepared)
    {
        litryn_compose_prepared_facts f;
        litryn_compose_prepared_get(c->prepared, &f);
        far = f.right_end > far ? f.right_end : far;
        far = f.left_end > far ? f.left_end : far;
    }
    const state *states = b->states.data;
    for (size_t i = c->first_state; i < c->first_state + c->state_count; ++i)
    {
        if (states[i].prefix)
        {
            litryn_compose_prefix_facts f;
            litryn_compose_prefix_get_facts(states[i].prefix, &f);
            far = f.logical_end > far ? f.logical_end : far;
        }
    }
    return far;
}

size_t litryn_optimizer_fast_back(const builder *b, const candidate *c)
{
    const litryn_line_plan_line *l = &c->line;
    size_t near = l->visible_end < l->consumed_boundary ? l->visible_end : l->consumed_boundary;
    if (c->prepared)
    {
        litryn_compose_prepared_facts f;
        litryn_compose_prepared_get(c->prepared, &f);
        near = f.left_start < near ? f.left_start : near;
    }
    const state *states = b->states.data;
    for (size_t i = c->first_state; i < c->first_state + c->state_count; ++i)
    {
        if (states[i].prefix)
        {
            litryn_compose_prefix_facts f;
            litryn_compose_prefix_get_facts(states[i].prefix, &f);
            near = f.logical_start < near ? f.logical_start : near;
        }
    }
    return near;
}

/* A selected state's facts: those the verify control compares, which hold no state's number. */
static bool same_selected(const state *x, const state *y)
{
    bool same = x->candidate == y->candidate && x->automatic == y->automatic &&
                x->discretionaries == y->discretionaries && x->lines == y->lines &&
                x->score == y->score && x->overflow == y->overflow && x->parts == y->parts &&
                x->fitness == y->fitness && x->discretionary == y->discretionary &&
                x->hyphens == y->hyphens && x->retired == y->retired &&
                x->tolerance == y->tolerance && x->record_count == y->record_count &&
                x->fast_records == y->fast_records &&
                x->expansion_range.start == y->expansion_range.start &&
                x->expansion_range.end == y->expansion_range.end &&
                x->prepared_use.incoming_prefix == y->prepared_use.incoming_prefix &&
                x->prepared_use.has_left_splice_floor == y->prepared_use.has_left_splice_floor &&
                (!x->prepared_use.has_left_splice_floor ||
                 x->prepared_use.left_splice_floor == y->prepared_use.left_splice_floor) &&
                (x->prepared || x->prepare_selected) == (y->prepared || y->prepare_selected);
    for (size_t k = 0; same && k < x->record_count && k < 2; ++k)
    {
        const litryn_paragraph_optimizer_line *a = &x->records[k];
        const litryn_paragraph_optimizer_line *c = &y->records[k];
        same = a->selected.logical_start == c->selected.logical_start &&
               a->selected.visible_end == c->selected.visible_end &&
               a->selected.consumed_boundary == c->selected.consumed_boundary &&
               a->selected.end == c->selected.end &&
               a->selected.continuation == c->selected.continuation &&
               a->selected.source_index == c->selected.source_index && a->badness == c->badness &&
               a->line_demerits == c->line_demerits &&
               a->cumulative_demerits == c->cumulative_demerits &&
               a->cumulative_demerit_parts == c->cumulative_demerit_parts &&
               a->overflow == c->overflow && a->cumulative_overflow == c->cumulative_overflow &&
               a->final_advance == c->final_advance && a->natural_advance == c->natural_advance &&
               a->stretch == c->stretch && a->shrink == c->shrink && a->residual == c->residual &&
               a->fitness == c->fitness && a->tolerance == c->tolerance &&
               a->fitting_target == c->fitting_target &&
               x->expansion_records[k].applied == y->expansion_records[k].applied &&
               x->expansion_records[k].demerits == y->expansion_records[k].demerits &&
               x->tracking_records[k].applied == y->tracking_records[k].applied &&
               x->tracking_records[k].demerits == y->tracking_records[k].demerits;
    }
    return same;
}

/* Searches again from the head's checkpoint before the one the search last loaded, up to that one,
 * whose loaded states then take the lines and predecessors the graft's search gives them. */
static litryn_result graft(builder *b, size_t first, size_t last, size_t start,
                           const state *summary, litryn_paragraph_optimizer_paragraph *paragraph,
                           bool retire, bool window, litryn_optimizer_resumption *x, bool *grafted)
{
    x->graft_at = x->loaded;
    x->graft_count = x->loaded_count;
    x->stop = x->candidate;
    litryn_optimizer_resume_back(x);
    x->grafting = true;
    x->grafted = false;
    bool restart = false;
    const litryn_result status =
        search_segment(b, first, last, start, summary, paragraph, retire, window, x, &restart);
    x->grafting = false;
    *grafted = status == LITRYN_OK && x->grafted && !restart &&
               b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
    return status;
}

/* One search of a segment, resumed from the paragraph's kept search where it can be, its
 * selection traced (b->reverse) and kept for the next, with the lines it keeps (b->found).
 * Where the selection leaves the frontier it resumed at by a state whose line it does not hold,
 * it resumes again further back. With reuse_verify a resumed search is checked against the same
 * search from the paragraph's start, keeping its checkpoints: every frontier, selected state and
 * line equal (PARAGRAPH_OPTIMIZATION "Resumed search"). */
static litryn_result resumed_search(builder *b, size_t first, size_t last, size_t start,
                                    const state *summary,
                                    litryn_paragraph_optimizer_paragraph *paragraph, bool retire,
                                    bool window, bool *restart)
{
    litryn_optimizer_resumption *x = &b->fast->resumption;
    litryn_optimizer_resume_let_go(x->kept);
    x->kept = NULL;
    x->keep = false;
    /* Width retirement decides from widths alone, and without the window of lines no start
     * closes by another state's total: every decision past a checkpoint reads its states' keys,
     * but for better() between two paths into one slot (PARAGRAPH_OPTIMIZATION "Cost to go"). */
    x->key_local = retire && !window;
    x->head = x->tail = NULL;
    x->head_entry = x->converged = SIZE_MAX;
    x->layout = NULL;
    x->layout_count = 0;
    if (first == 0)
    {
        TRY(litryn_optimizer_resume_find(b, last, start, summary, retire, window, x));
    }
    bool held = false;
    for (;;)
    {
        TRY(search_segment(b, first, last, start, summary, paragraph, retire, window, x, restart));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        x->restarted = *restart;
        if (*restart)
        {
            /* Kept to where it restarts, with no selection. */
            litryn_vector_clear(&b->reverse);
            break;
        }
        TRY(trace(b, x, last, &held));
        while (!held && x->head_entry != SIZE_MAX)
        {
            /* The selection left the loaded frontier by another state than the head's does, or one
             * whose line it does not hold: the lines before it are searched again from an earlier
             * checkpoint up to that frontier. */
            ++b->report.interactive.resume_grafts;
            /* A graft's states come before the frontier it gives predecessors: its log ends. */
            x->logging = false;
            bool grafted = false;
            TRY(graft(b, first, last, start, summary, paragraph, retire, window, x, &grafted));
            if (!grafted)
            {
                break;
            }
            TRY(trace(b, x, last, &held));
        }
        if (held)
        {
            break;
        }
        ++b->report.interactive.resume_restarts;
        litryn_optimizer_resume_back(x);
    }
    if (!x->keep)
    {
        return LITRYN_OK;
    }
    if (!*restart)
    {
        TRY(litryn_optimizer_resume_found(b, x));
    }
    TRY(litryn_optimizer_resume_keep(b, last, x));
    if (!b->request->reuse_verify || (!x->head && !x->tail) || !x->kept)
    {
        return LITRYN_OK;
    }
    /* The search from the paragraph's start, keeping the resumed one's checkpoints. */
    litryn_vector *cold = &b->fast->cold;
    litryn_vector *layout = &b->fast->layout;
    litryn_vector_clear(cold);
    litryn_vector_clear(layout);
    for (size_t i = b->reverse.length; i > 0; --i)
    {
        const state s = ((const state *)b->states.data)[((const size_t *)b->reverse.data)[i - 1]];
        if (s.taken)
        {
            TRY(taken_states(b, &s, cold));
        }
        TRY(litryn_vector_append(cold, &s, 1));
    }
    const litryn_optimizer_resume *resumed = x->kept;
    for (size_t i = 0; i < litryn_optimizer_resume_checkpoints(resumed); ++i)
    {
        litryn_optimizer_kept_frontier f;
        litryn_optimizer_resume_checkpoint(resumed, i, &f);
        TRY(litryn_vector_append(layout, &f.candidate, 1));
    }
    x->kept = NULL;
    x->head = x->tail = NULL;
    x->head_entry = x->converged = SIZE_MAX;
    x->settled = SIZE_MAX;
    x->layout = layout->data;
    x->layout_count = layout->length;
    const bool restarted = *restart;
    *restart = false;
    litryn_result status =
        search_segment(b, first, last, start, summary, paragraph, retire, window, x, restart);
    bool same = status == LITRYN_OK && *restart == restarted &&
                b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
    if (same && restarted)
    {
        litryn_vector_clear(&b->reverse);
    }
    else if (same)
    {
        status = trace(b, x, last, &held);
        same = status == LITRYN_OK && held;
    }
    if (same)
    {
        status = litryn_optimizer_resume_keep(b, last, x);
        same = status == LITRYN_OK && litryn_optimizer_resume_equal(resumed, x->kept) &&
               b->reverse.length == cold->length;
    }
    const size_t *path = b->reverse.data;
    for (size_t i = 0; same && i < b->reverse.length; ++i)
    {
        same = same_selected(&((const state *)cold->data)[i],
                             &((const state *)b->states.data)[path[b->reverse.length - 1 - i]]);
    }
    litryn_optimizer_resume_let_go(x->kept);
    x->kept = (litryn_optimizer_resume *)resumed;
    x->layout = NULL;
    if (status != LITRYN_OK)
    {
        return status;
    }
    return same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result segment(builder *b, size_t first, size_t last, size_t start, state *summary,
                             litryn_paragraph_optimizer_paragraph *paragraph)
{
    /* A flow search selects over physical placement in the exact traversal. */
    if (!b->fast || (b->request->flow && !b->forced_capture))
    {
        return litryn_optimizer_exact_segment(b, first, last, start, summary, paragraph);
    }
    bool restart = false;
    const bool retire =
        retirement_applies(b, ((const candidate *)b->candidates.data)[first].line.paragraph);
    b->fast->segment_start = start;
    litryn_optimizer_resumption *x = &b->fast->resumption;
    const size_t found = b->found.length;
    /* A complete traversal searches a protruded paragraph in full, the definition width
     * retirement must equal; where retirement does not apply otherwise, the window of lines. */
    TRY(resumed_search(b, first, last, start, summary, paragraph, retire,
                       !retire && b->request->fitting && !b->options.complete_traversal, &restart));
    if (restart)
    {
        /* Searched again where retirement's exchange did not hold: in the window of lines, which
         * restarts nothing. The search that restarted is kept as any other: the next search of
         * the paragraph resumes it to where it restarts. */
        litryn_optimizer_resume_add(&b->paragraph_resume, x);
        restart = false;
        b->found.length = found;
        TRY(resumed_search(b, first, last, start, summary, paragraph, false, true, &restart));
    }
    if (b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        TRY(litryn_optimizer_finish_segment(b, last, summary));
    }
    /* Its search, kept with the plan the paragraph sets for the next search of the paragraph in
     * the same pass, whether this pass sets the paragraph or finds no feasible breaks. */
    litryn_optimizer_resume_add(&b->paragraph_resume, x);
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        b->found.length = found;
    }
    return LITRYN_OK;
}

litryn_result litryn_paragraph_optimizer_build_interactive(
    litryn_allocator allocator, const litryn_paragraph_optimizer_request *request,
    const litryn_paragraph_interactive_options *options, litryn_paragraph_optimizer_report *out)
{
    return litryn_optimizer_build_common(allocator, request, options, true, segment, out, NULL, 0,
                                         NULL);
}

litryn_result litryn_optimizer_expansion_verify(builder *b, const litryn_font_expansion_view *v,
                                                size_t first_line, size_t end_line)
{
    if (!b->fast || !b->fast->expansion.length || first_line >= end_line)
    {
        return LITRYN_OK;
    }
    if (end_line > v->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_compose_view composed;
    TRY(litryn_line_compose_get(b->result->composition, &composed));
    const expansion_selection *ranges = b->fast->expansion_selections.data;
    const size_t count = b->fast->expansion_selections.length;
    size_t at = 0;
    size_t hi = count;
    while (at < hi)
    {
        const size_t mid = at + (hi - at) / 2;
        if (ranges[mid].line < first_line)
        {
            at = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_font_expansion_intrinsic_certificate *certificates = b->fast->expansion.data;
    litryn_font_expansion_reader reader = {.view = v};
    const litryn_font_expansion_line final_line =
        litryn_font_expansion_line_at(&reader, end_line - 1);
    const size_t end = final_line.first_opportunity + final_line.opportunity_count;
    for (size_t i = litryn_font_expansion_line_at(&reader, first_line).first_opportunity; i < end;
         ++i)
    {
        const litryn_font_expansion_opportunity opportunity =
            litryn_font_expansion_opportunity_at(&reader, i);
        const litryn_font_expansion_opportunity *o = &opportunity;
        if (!fast_selected(b->result, o->line) || o->origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL)
        {
            continue;
        }
        const litryn_line_compose_cluster first_value =
            litryn_line_compose_cluster_at(&composed, o->first_cluster);
        const litryn_line_compose_cluster last_value =
            litryn_line_compose_cluster_at(&composed, o->first_cluster + o->cluster_count - 1);
        const litryn_line_compose_cluster *first = &first_value;
        const litryn_line_compose_cluster *last = &last_value;
        while (at < count && ranges[at].line < o->line)
        {
            ++at;
        }
        if (at == count || ranges[at].line != o->line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_optimizer_range range = ranges[at].range;
        if (first->logical_start < range.start ||
            last->logical_start + last->logical_length > range.end)
        {
            continue; /* A patch fragment was inspected by ordinary policy, never certified. */
        }
        size_t cluster = litryn_flow_cluster_lower(b->fast->flow, first->logical_start);
        if (cluster >= b->text.cluster_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t run = litryn_typesetting_cluster_at(&b->text, cluster).run;
        const litryn_font_expansion_intrinsic_certificate *c = &certificates[run];
        if (c->certified &&
            (c->limit.adjustable != o->adjustable || c->limit.stretch_ppm != o->stretch_ppm ||
             c->limit.shrink_ppm != o->shrink_ppm))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_tracking_verify(builder *b, const litryn_tracking_view *v)
{
    if (!b->fast || !b->options.tracking_intrinsic)
    {
        return LITRYN_OK;
    }
    litryn_line_compose_view composed;
    TRY(litryn_line_compose_get(b->result->composition, &composed));
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_tracking_opportunity *o = &v->opportunities[i];
        if (!fast_selected(b->result, o->line))
        {
            continue;
        }
        litryn_tracking_intrinsic_cluster sides[2];
        const litryn_tracking_cluster *source[2] = {&o->left, &o->right};
        for (size_t k = 0; k < 2; ++k)
        {
            const litryn_tracking_cluster *c = source[k];
            sides[k] =
                (litryn_tracking_intrinsic_cluster){.display_utf8 = c->display_utf8,
                                                    .display_length = c->display_length,
                                                    .logical_start = c->logical_start,
                                                    .logical_length = c->logical_length,
                                                    .affinity = c->affinity,
                                                    .origin_mask = c->origin_mask,
                                                    .key = c->key,
                                                    .face = c->face,
                                                    .script = c->script,
                                                    .shaping_direction = c->shaping_direction,
                                                    .final_direction = c->final_direction,
                                                    .final_level = c->final_level,
                                                    .units_per_em = c->units_per_em,
                                                    .design_advance = c->design_advance,
                                                    .natural_advance = c->natural_advance};
        }
        litryn_tracking_intrinsic_certificate cert;
        ++b->report.interactive.selected_tracking_verifications;
        TRY(tracking_pair(b, litryn_line_compose_line_at(&composed, o->line).paragraph, sides[0],
                          sides[1], &cert));
        if (!cert.certified || cert.capacity.adjustable != o->adjustable ||
            cert.capacity.stretch != o->stretch || cert.capacity.shrink != o->shrink ||
            b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            ++b->report.interactive.tracking_certificate_mismatches;
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}
