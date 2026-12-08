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
 * stays strict in exact layout units along every exchange link. */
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
    size_t automatic, discretionaries, lines;
    bool folded, guard;
    bool midpoint; /* An older group retired against this boundary. */
} active_group;

/* A paragraph's vertical certificates. A mixed one (not is_uniform) also keeps a range-maximum
 * table over its runs [run_first, run_first + run_count): level k (from 1) at levels + (k - 1) *
 * run_count holds, at i, the join of runs [i, i + 2^k), so any line's runs join in two reads. */
typedef struct paragraph_vertical_facts
{
    litryn_paragraph_vertical floor, uniform;
    bool certified, is_uniform;
    size_t run_first, run_count;
    const litryn_paragraph_vertical *levels;
} paragraph_vertical_facts;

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
    bool valid;
} tracking_point;

typedef struct tracking_side
{
    litryn_tracking_intrinsic_cluster first, last;
    tracking_total stretch, shrink;
    size_t count;
    litryn_layout_unit space_stretch, space_shrink;
    bool valid, spacing_valid;
    /* Desired spacing (LANGUAGE_12 §6) of the piece's own clusters, as composition sets it (its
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
    litryn_vector active, prepared, selected, expansion, tracking_sides;
    litryn_vector run_vertical, paragraph_vertical;
    /* Per paragraph, whether the arrays above hold its entries: each is built the first time its
     * paragraph searches, as only searching reads it and every reader stays inside one line. */
    litryn_vector filled;
    /* Space and tracking points of the searched paragraphs only (an edit searches a few of a long
     * story's paragraphs), one block per paragraph: cluster_run entries, ordered by cluster. */
    litryn_vector space_runs, tracking_runs;
    size_t space_cursor, tracking_cursor; /* The run of the last read. */
    litryn_vector blocks;                 /* cluster_block: the runs' storage, carved in order. */
    size_t block_used;                    /* Bytes taken of the last block. */
} litryn_optimizer_fast_index;

typedef struct cluster_block
{
    void *data;
    size_t size;
} cluster_block;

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

/* bytes at align from the last block, or a new block: storage that never moves, freed whole. */
static litryn_result cluster_carve(litryn_vector *blocks, size_t *used, size_t bytes, size_t align,
                                   void **out)
{
    cluster_block *last =
        blocks->length ? (cluster_block *)blocks->data + blocks->length - 1 : NULL;
    size_t at = last ? (*used + align - 1) / align * align : 0;
    if (!last || at > last->size || bytes > last->size - at)
    {
        const size_t size = bytes > CLUSTER_BLOCK_BYTES ? bytes : CLUSTER_BLOCK_BYTES;
        TRY(litryn_vector_reserve(blocks, blocks->length + 1));
        cluster_block made = {NULL, size};
        TRY(litryn_allocate(blocks->allocator, size, _Alignof(max_align_t), &made.data));
        TRY(litryn_vector_append(blocks, &made, 1)); /* Reserved: cannot fail. */
        last = (cluster_block *)blocks->data + blocks->length - 1;
        at = 0;
    }
    *out = (unsigned char *)last->data + at;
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
static litryn_result cluster_entries(litryn_vector *blocks, size_t *used, litryn_vector *runs,
                                     size_t width, size_t align, size_t first, size_t end,
                                     void **out)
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
    TRY(cluster_carve(blocks, used, (end - first) * width, align, &data));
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
                                               .natural_advance = c->geometry.base_advance};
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
        if (b->text.scalars[mid].logical_start < logical)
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

static size_t opportunity_after(const builder *b, size_t logical)
{
    size_t lo = 0;
    size_t hi = b->breaks.opportunity_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (b->breaks.opportunities[mid].logical_boundary <= logical)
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

static bool tracking_indexed(const builder *b)
{
    return b->request->tracking_policy || b->request->fitting || b->request->desired ||
           b->options.reconstructed_spacing_intrinsic || b->options.discretionary_intrinsic;
}

/* The side summary a piece's cluster view was indexed in, if any. */
static const tracking_side *indexed_side(const builder *b, const litryn_compose_cluster_view *v)
{
    return v->clusters && v->cache_index < b->fast->tracking_sides.length
               ? &((const tracking_side *)b->fast->tracking_sides.data)[v->cache_index]
               : NULL;
}

/* A piece's desired spacing (LANGUAGE_12 §6), by the rule litryn_desired_line applies to the
 * clusters composition makes of it: word spacing on each word space but its suppressed suffix,
 * letter spacing between adjacent eligible clusters of one class. */
static litryn_result piece_desired(builder *b, const litryn_compose_cluster_view *v,
                                   tracking_side *out)
{
    out->desired_valid = v->valid && v->clusters;
    const size_t kept = v->count - v->suppressed_count;
    litryn_desired_class previous = {0};
    for (size_t i = 0; out->desired_valid && i < v->count; ++i)
    {
        const litryn_shaped_cluster *c = &v->clusters[i];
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
static litryn_result tracking_index(builder *b, size_t first, size_t end)
{
    if (!tracking_indexed(b) || first == end)
    {
        return LITRYN_OK;
    }
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(b->text.itemization, &text));
    size_t scalar = scalar_at(b, b->text.clusters[first].logical_start);
    size_t bad = 0;
    size_t uncertified = 0;
    size_t negative_glyphs = 0;
    size_t opportunity = opportunity_after(b, b->text.clusters[first].logical_start);
    tracking_total stretch = {0};
    tracking_total shrink = {0};
    tracking_point *points = NULL;
    TRY(cluster_entries(&b->fast->blocks, &b->fast->block_used, &b->fast->tracking_runs,
                        sizeof(tracking_point), _Alignof(tracking_point), first, end,
                        (void **)&points));
    for (size_t i = first; i < end; ++i)
    {
        const litryn_typesetting_cluster *c = &b->text.clusters[i];
        const litryn_typesetting_run *r = &b->text.runs[c->run];
        unsigned char base = b->text.paragraphs[r->paragraph].base_level;
        bool barrier = false;
        while (opportunity < b->breaks.opportunity_count &&
               b->breaks.opportunities[opportunity].logical_boundary <= c->logical_start)
        {
            barrier |= b->breaks.opportunities[opportunity].kind == LITRYN_LINEBREAK_MANDATORY;
            ++opportunity;
        }
        while (scalar < b->text.scalar_count &&
               b->text.scalars[scalar].logical_start < c->logical_start)
        {
            ++scalar;
        }
        const litryn_typesetting_scalar *a =
            scalar < b->text.scalar_count ? &b->text.scalars[scalar] : NULL;
        tracking_point v = {.bad_before = bad, .negative_glyphs_before = negative_glyphs};
        if (b->request->fitting)
        {
            for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
            {
                ++b->report.interactive.fitting_glyph_visits;
                negative_glyphs += b->text.glyphs[g].x_advance < 0;
            }
        }
        v.negative_glyphs_after = negative_glyphs;
        v.valid = a && a->logical_start == c->logical_start &&
                  a->logical_length == c->logical_length && c->logical_length && a->level == base &&
                  r->level == base;
        b->report.interactive.tracking_cluster_queries += b->request->tracking_policy != NULL;
        b->report.interactive.fitting_index_clusters += b->request->fitting != NULL;
        if (v.valid)
        {
            litryn_shaped_cluster geometry = {.display_utf8 = text.utf8 + c->logical_start,
                                              .display_length = c->logical_length,
                                              .logical_start = c->logical_start,
                                              .logical_length = c->logical_length,
                                              .affinity = LITRYN_LINE_COMPOSE_BEFORE,
                                              .level = base,
                                              .direction = r->direction};
            TRY(litryn_flow_visit_fragments(b->fast->flow, c->logical_start,
                                            c->logical_start + c->logical_length, tracking_geometry,
                                            &geometry.geometry));
            v.cluster = intrinsic_cluster(&geometry);
            if (b->request->fitting && v.cluster.design_advance < 0)
            {
                v.valid = false;
            }
        }
        if (i && b->request->tracking_policy)
        {
            /* The paragraph's first cluster has no neighbour in it. */
            const tracking_point *prev = i > first ? &points[i - 1 - first] : NULL;
            const litryn_typesetting_cluster *pc = &b->text.clusters[i - 1];
            bool adjacent = prev && !barrier && b->text.runs[pc->run].paragraph == r->paragraph &&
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
           SAME(key.language.length) && SAME(key.features_on) && SAME(key.features_off) &&
           SAME(key.tracking.numerator) && SAME(key.tracking.denominator) &&
           SAME(key.tracking.negative) && litryn_typesetting_same_position(&a->key, &z->key) &&
           SAME(key.size.absolute.numerator) && SAME(key.size.absolute.denominator) &&
           SAME(key.size.absolute.negative) && SAME(key.size.em.numerator) &&
           SAME(key.size.em.denominator) && SAME(key.size.em.negative) && SAME(key.weight) &&
           SAME(key.style) && SAME(face.value) && SAME(script.tag[0]) && SAME(script.tag[1]) &&
           SAME(script.tag[2]) && SAME(script.tag[3]) && SAME(shaping_direction) &&
           SAME(final_direction) && SAME(final_level) && SAME(units_per_em) && SAME(design_advance);
#undef SAME
}

/* Patch spaces borrow a certificate only after proving the entire ordinary
 * request equals that original space. Generated/mixed/changed spaces stay exact. */
static litryn_result patch_spaces(builder *b, const litryn_compose_cluster_view *v,
                                  bool reconstructed, tracking_side *out)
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
        size_t logical_last = c->level & 1 ? 0 : v->count - 1;
        if (c->display_length != 1 || c->logical_length != 1 ||
            c->geometry.origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL || i == logical_last)
        {
            out->spacing_valid = false;
            continue;
        }
        size_t index = litryn_flow_cluster_lower(b->fast->flow, c->logical_start);
        litryn_tracking_intrinsic_cluster actual = intrinsic_cluster(c);
        const tracking_point *original = TRACKING_AT(b, index);
        const space_point *space = SPACE_AT(b, index);
        if (!original || !space || !original->valid ||
            !same_original_space(&actual, &original->cluster) ||
            space->unsuppressed_before != space->unsuppressed_after)
        {
            out->spacing_valid = false;
            continue;
        }
        TRY(add(out->space_stretch, space->capacity.stretch, &out->space_stretch));
        TRY(add(out->space_shrink, space->capacity.shrink, &out->space_shrink));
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
        litryn_result status = patch_spaces(b, &v, facts.reconstruction && !side, &s);
        if (status == LITRYN_OK && b->request->desired)
        {
            status = piece_desired(b, &v, &s);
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
            status = litryn_vector_append(&b->fast->tracking_sides, &s, 1);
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

/* At most three proved physical pieces; no heap allocation or candidate bidi. */
static litryn_result tracking_facts(builder *b, size_t start, size_t end,
                                    const litryn_compose_prefix *prefix,
                                    const litryn_compose_prepared_boundary *left, evaluated *out,
                                    bool *eligible)
{
    *eligible = true;
    if (!b->request->tracking_policy || out->lines[0].end != LITRYN_LINEFLOW_SOFT_WRAP)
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
    bool rtl = b->text.paragraphs[out->lines[0].paragraph].base_level & 1;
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
    bool rtl = b->text.paragraphs[out->lines[0].paragraph].base_level & 1;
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
    if (cert.allowance.left < 0 || cert.allowance.right < 0 ||
        (!cert.certified &&
         (cert.allowance.left || cert.allowance.right || cert.allowance.justify)))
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
                         out->lines[0].display_length != 0 &&
                         out->lines[0].end == LITRYN_LINEFLOW_SOFT_WRAP;
    litryn_layout_unit extra = rtl ? cert.allowance.right : cert.allowance.left;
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
        const litryn_typesetting_run *r = &b->text.runs[i];
        if (r->object)
        {
            /* A fixed box (LANGUAGE_12 §5): ordinary analysis asks no policy and gives it none. */
            certificates[i] = (litryn_font_expansion_intrinsic_certificate){.certified = true};
            continue;
        }
        litryn_font_expansion_intrinsic_request q = {.paragraph = r->paragraph,
                                                     .linebreak = b->request->linebreak,
                                                     .key = r->key,
                                                     .face = r->face,
                                                     .script = r->script,
                                                     .shaping_direction = r->direction,
                                                     .units_per_em = r->units_per_em,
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

static litryn_result expansion_facts(builder *b, size_t start, size_t end,
                                     const litryn_compose_prefix *prefix,
                                     const litryn_compose_prepared_boundary *left, evaluated *out)
{
    out->expansion_range = (litryn_optimizer_range){.start = start, .end = end};
    if (!b->request->expansion_policy || out->lines[0].end != LITRYN_LINEFLOW_SOFT_WRAP)
    {
        return LITRYN_OK;
    }
    expansion_query q = {.b = b, .line = &out->expansion[0], .valid = true};
    const litryn_shaped_fragment *fragments;
    size_t count;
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
    if (out->vertical.above < 0 || out->vertical.below < 0 ||
        out->vertical.above > INT64_MAX - out->vertical.below)
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        out->certified = false;
    }
    return LITRYN_OK;
}

/* An inline object's run (LANGUAGE_12 §5): its box, not its font, sets its extents, its height
 * above the baseline and maths' depth below it, as composition rounds them
 * (litryn_line_compose_run.object_ascent and object_descent). Lengths composition would refuse are
 * left uncertified, so such a line is composed and refused there. */
static litryn_result vertical_object(builder *b, const litryn_typesetting_run *r,
                                     const litryn_shaped_fragment *fragment,
                                     litryn_paragraph_vertical_certificate *out)
{
    *out = (litryn_paragraph_vertical_certificate){0};
    litryn_paragraph_vertical box = {0};
    if ((!r->math || r->object_height.absolute.numerator) &&
        litryn_layout_from_length(r->object_height, &box.above) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (r->math && r->object_depth.absolute.numerator &&
        litryn_layout_from_length(r->object_depth, &box.below) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (box.above < 0 || box.below < 0)
    {
        return LITRYN_OK;
    }
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_vertical_intrinsic_request q = {.paragraph = r->paragraph,
                                                           .linebreak = b->request->linebreak,
                                                           .fragment = fragment,
                                                           .object = true,
                                                           .object_extents = box};
    ++b->report.interactive.vertical_certificate_calls;
    TRY(f->vertical_intrinsic(f->vertical_user, &q, out));
    if (out->vertical.above < 0 || out->vertical.below < 0 ||
        out->vertical.above > INT64_MAX - out->vertical.below)
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        out->certified = false;
    }
    return LITRYN_OK;
}

/* One certificate per shaped run. A paragraph whose runs all resolve to one value
 * answers a line in constant time; a mixed paragraph scans a line's runs, charged. */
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
            (paragraph_vertical_facts){
                .floor = floor.vertical, .certified = floor.certified, .is_uniform = true};
    }
    paragraph_vertical_facts *paragraphs = b->fast->paragraph_vertical.data;
    litryn_paragraph_vertical_certificate *runs = b->fast->run_vertical.data;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_typesetting_run *r = &b->text.runs[i];
        const litryn_shaped_fragment fragment = {.key = r->key,
                                                 .face = r->face,
                                                 .script = r->script,
                                                 .shaping_direction = r->direction,
                                                 .units_per_em = r->units_per_em,
                                                 .origin_mask = LITRYN_FONT_EXPANSION_ORIGINAL};
        litryn_paragraph_vertical_certificate c = {0};
        if (!r->object)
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
        runs[i] = c;
        paragraph_vertical_facts *facts = &paragraphs[r->paragraph];
        litryn_paragraph_vertical joined = facts->floor;
        vertical_join(&joined, c.vertical);
        facts->certified = facts->certified && c.certified;
        const bool opening = i == first;
        facts->is_uniform =
            facts->is_uniform && (opening || (joined.above == facts->uniform.above &&
                                              joined.below == facts->uniform.below));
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
    if (depth > SIZE_MAX / n || depth * n > SIZE_MAX / sizeof(litryn_paragraph_vertical))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_paragraph_vertical *levels = NULL;
    TRY(cluster_carve(&b->fast->blocks, &b->fast->block_used,
                      depth * n * sizeof(litryn_paragraph_vertical),
                      _Alignof(litryn_paragraph_vertical), (void **)&levels));
    for (size_t k = 1; k <= depth; ++k)
    {
        litryn_paragraph_vertical *level = levels + (k - 1) * n;
        const size_t half = (size_t)1 << (k - 1);
        for (size_t i = 0; i + 2 * half <= n; ++i)
        {
            const litryn_paragraph_vertical *below = k == 1 ? NULL : levels + (k - 2) * n;
            level[i] = below ? below[i] : runs[first + i].vertical;
            vertical_join(&level[i], below ? below[i + half] : runs[first + i + 1].vertical);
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
    litryn_paragraph_vertical result = facts->floor;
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
            vertical_join(&result, certificate.vertical);
        }
    }
    if (from < to)
    {
        if (facts->is_uniform)
        {
            vertical_join(&result, facts->uniform);
        }
        else
        {
            const size_t first =
                b->text.clusters[litryn_flow_cluster_lower(b->fast->flow, from)].run;
            const size_t last =
                b->text.clusters[litryn_flow_cluster_lower(b->fast->flow, to) - 1].run;
            const litryn_paragraph_vertical_certificate *runs = b->fast->run_vertical.data;
            if (first < facts->run_first || last < first ||
                last - facts->run_first >= facts->run_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A line's runs are its paragraph's. */
            }
            if (first == last)
            {
                vertical_join(&result, runs[first].vertical);
            }
            else
            {
                /* Two overlapping powers of two cover the line's runs: the join is exact. */
                size_t k = 0;
                while (((size_t)2 << k) <= last - first + 1)
                {
                    ++k;
                }
                const litryn_paragraph_vertical *level = facts->levels + (k - 1) * facts->run_count;
                vertical_join(&result, level[first - facts->run_first]);
                vertical_join(&result, level[last + 1 - ((size_t)1 << k) - facts->run_first]);
            }
        }
    }
    edge->certified_vertical = result;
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
    TRY(litryn_vector_init(&b->fast->selected, b->result->allocator, sizeof(prepared_selection),
                           _Alignof(prepared_selection)));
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
                  {&b->fast->run_vertical, b->text.run_count,
                   sizeof(litryn_paragraph_vertical_certificate),
                   _Alignof(litryn_paragraph_vertical_certificate), vertical_indexed(b)},
                  {&b->fast->filled, paragraphs, 1, 1, true}};

    TRY(litryn_vector_init(&b->fast->space_runs, b->result->allocator, sizeof(cluster_run),
                           _Alignof(cluster_run)));
    TRY(litryn_vector_init(&b->fast->tracking_runs, b->result->allocator, sizeof(cluster_run),
                           _Alignof(cluster_run)));
    TRY(litryn_vector_init(&b->fast->blocks, b->result->allocator, sizeof(cluster_block),
                           _Alignof(cluster_block)));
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
    unsigned char *filled = b->fast->filled.data;
    for (size_t i = 0; i < paragraphs; ++i)
    {
        filled[i] = 0;
    }
    if (tracking_indexed(b))
    {
        TRY(litryn_vector_init(&b->fast->tracking_sides, b->result->allocator,
                               sizeof(tracking_side), _Alignof(tracking_side)));
    }
    return LITRYN_OK;
}

/* Space points of one paragraph's clusters [first, end): they restart at its first cluster. */
static litryn_result space_index(builder *b, size_t first, size_t end)
{
    if (first == end)
    {
        return LITRYN_OK;
    }
    size_t scalar = scalar_at(b, b->text.clusters[first].logical_start);
    size_t previous_paragraph = SIZE_MAX;
    size_t bad = 0;
    size_t opportunity = opportunity_after(b, b->text.clusters[first].logical_start);
    int64_t stretch = 0;
    int64_t shrink = 0;
    size_t unsuppressed = 0;
    size_t suppressed = 0;
    space_point *points = NULL;
    TRY(cluster_entries(&b->fast->blocks, &b->fast->block_used, &b->fast->space_runs,
                        sizeof(space_point), _Alignof(space_point), first, end, (void **)&points));
    for (size_t i = first; i < end; ++i)
    {
        const litryn_typesetting_cluster *c = &b->text.clusters[i];
        const litryn_typesetting_run *r = &b->text.runs[c->run];
        bool barrier = r->paragraph != previous_paragraph;
        while (opportunity < b->breaks.opportunity_count &&
               b->breaks.opportunities[opportunity].logical_boundary <= c->logical_start)
        {
            barrier |= b->breaks.opportunities[opportunity].kind == LITRYN_LINEBREAK_MANDATORY;
            ++opportunity;
        }
        if (barrier)
        {
            stretch = shrink = 0;
            bad = 0;
            unsuppressed = suppressed = 0;
        }
        while (scalar < b->text.scalar_count &&
               b->text.scalars[scalar].logical_start < c->logical_start)
        {
            ++scalar;
        }
        const litryn_typesetting_scalar *s =
            scalar < b->text.scalar_count ? &b->text.scalars[scalar] : NULL;
        /* One scalar per cluster proves every possible L1/L2 boundary is a
         * cluster boundary, without constructing a candidate bidi line. Wider
         * clusters conservatively use the exact evaluator. */
        bool certified =
            s && s->logical_start == c->logical_start && s->logical_length == c->logical_length;
        /* A tab's advance depends on where its line starts: a line holding one is composed. An
         * inline object (LANGUAGE_12 §5) is indexed as its box: its advance the line index's unit
         * for it (lineflow), its height its run's vertical certificate (vertical_index). It is
         * no word space: its capacity is its maths glue's alone (below). */
        certified &= !(c->flags & LITRYN_TYPESETTING_CLUSTER_TAB);
        space_point p = {.stretch_before = stretch,
                         .shrink_before = shrink,
                         .bad_before = bad,
                         .unsuppressed_before = unsuppressed,
                         .suppressed_before = suppressed,
                         .suffix = c->logical_start,
                         .discarded = r->object && r->math_gap};
        if (certified && s->value == 0x20 && c->logical_length == 1)
        {
            litryn_spacing_space kind;
            TRY(litryn_spacing_original_kind(s, c->logical_start, c->logical_length, &kind));
            p.ordinary = kind == LITRYN_SPACING_ORDINARY_SPACE;
            if (p.ordinary && i > first && !barrier)
            {
                const space_point *previous = &points[i - 1 - first];
                const litryn_typesetting_cluster *pc = &b->text.clusters[i - 1];
                if (previous->ordinary &&
                    pc->logical_start + pc->logical_length == c->logical_start)
                {
                    p.suffix = previous->suffix;
                }
            }
            /* L1 can reset trailing whitespace. Cache only spaces whose level
             * already equals the paragraph base when capacities depend on it. */
            if (b->request->spacing_policy &&
                r->level != b->text.paragraphs[r->paragraph].base_level)
            {
                certified = false;
            }
            if (certified && b->request->spacing_policy)
            {
                int64_t design = 0;
                for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
                {
                    TRY(add(design, b->text.glyphs[g].x_advance, &design));
                }
                litryn_spacing_intrinsic_request q = {.linebreak = b->request->linebreak,
                                                      .space = kind,
                                                      .origin = LITRYN_LINE_DISCRETIONARY_ORIGINAL,
                                                      .logical_start = c->logical_start,
                                                      .logical_length = c->logical_length,
                                                      .affinity = LITRYN_LINE_COMPOSE_BEFORE,
                                                      .key = r->key,
                                                      .face = r->face,
                                                      .script = r->script,
                                                      .level = r->level,
                                                      .direction = r->direction,
                                                      .design_advance = design,
                                                      .units_per_em = r->units_per_em};
                ++b->report.interactive.intrinsic_calls;
                litryn_spacing_intrinsic_certificate certificate = {0};
                TRY(b->intrinsic(b->intrinsic_user, &q, &certificate));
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
        else if (certified && r->object && b->request->spacing_policy && c->glyph_count &&
                 (b->text.glyphs[c->first_glyph + c->glyph_count - 1].flags &
                  LITRYN_TYPESETTING_GLYPH_MATH_GLUE))
        {
            /* A maths cluster holding stretchable spaces (litryn_math_glue): in a justified line
             * one opportunity of its own, TeX's capacity, as justification takes it (never the
             * spacing policy's); a discarded gap's goes with the line's suppressed suffix. */
            litryn_layout_unit size;
            TRY(litryn_layout_from_length(r->key.size, &size));
            TRY(litryn_math_glue_capacity(b->text.glyphs + c->first_glyph, c->glyph_count, size,
                                          r->units_per_em, &p.capacity.stretch,
                                          &p.capacity.shrink));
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

litryn_result litryn_optimizer_fast_paragraph(builder *b, size_t paragraph)
{
    if (!b->fast || paragraph >= b->fast->filled.length ||
        ((const unsigned char *)b->fast->filled.data)[paragraph])
    {
        return LITRYN_OK;
    }
    ((unsigned char *)b->fast->filled.data)[paragraph] = 1;
    /* Its runs, and their clusters, are contiguous. */
    size_t lo = 0;
    size_t hi = b->text.run_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (b->text.runs[mid].paragraph < paragraph)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    size_t end = lo;
    while (end < b->text.run_count && b->text.runs[end].paragraph == paragraph)
    {
        ++end;
    }
    const size_t first_cluster = lo < end ? b->text.runs[lo].first_cluster : 0;
    const size_t end_cluster =
        lo < end ? b->text.runs[end - 1].first_cluster + b->text.runs[end - 1].cluster_count : 0;
    if (end_cluster > b->text.cluster_count || first_cluster > end_cluster)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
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
    if (vertical_indexed(b))
    {
        TRY(vertical_index(b, paragraph, lo, end));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    return tracking_index(b, first_cluster, end_cluster);
}

void litryn_optimizer_fast_destroy(builder *b)
{
    if (!b->fast)
    {
        return;
    }
    litryn_compose_prepared_boundary **prepared = b->fast->prepared.data;
    for (size_t i = 0; i < b->fast->prepared.length; ++i)
    {
        litryn_compose_prepared_destroy(prepared[i]);
    }
    litryn_vector_destroy(&b->fast->prepared);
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
    litryn_vector_destroy(&b->fast->filled);
    litryn_deallocate(b->result->allocator, b->fast, sizeof(*b->fast),
                      _Alignof(litryn_optimizer_fast_index));
    b->fast = NULL;
}

/* One compact fragment formula for safe, LEFT-prepared and RIGHT-prefix lines.
 * Only unchanged middle clusters enter the capacity/suffix index. Each original
 * run fragment keeps its exact rounding boundary; patch widths are already final. */
/* The fixed letter spacing (LANGUAGE_12 §6) of a line's pieces: an incoming patch, the original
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

static litryn_result fragment_facts(builder *b, size_t start, size_t end, bool suppress,
                                    litryn_layout_unit prefix, litryn_layout_unit left,
                                    bool incoming, const tracked_pieces *pieces,
                                    litryn_justification_line *f, bool *eligible, size_t *retained)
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
    /* Desired spacing (LANGUAGE_12 §6), which the index's widths lack: a line of original text,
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
        litryn_desired_class firsts[3] = {none, none, none}, lasts[3] = {none, none, none};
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
    TRY(litryn_flow_measure_found(flow, start, first, end, last, &f->natural_advance));
    f->effective_natural_advance = f->natural_advance;
    if (kept != last)
    {
        ++b->report.interactive.range_queries;
        b->report.interactive.incoming_prefix_range_queries += incoming;
        TRY(litryn_flow_measure_found(flow, start, first, suffix, kept,
                                      &f->effective_natural_advance));
    }
    /* Fixed letter spacing (LANGUAGE_12 §6), which the index's and patches' widths lack: its line's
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
    const litryn_linebreak_opportunity *o = &b->breaks.opportunities[c->line.source_index];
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
                       0, false, &whole, &out->facts[0], &eligible, &retained));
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
    return expansion_facts(b, start, retained, NULL, NULL, out);
}

static litryn_result prepare_candidate(builder *b, candidate *c, size_t segment_start)
{
    TRY(litryn_optimizer_charge(b, LITRYN_PARAGRAPH_WORK_MATERIALIZATIONS));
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
        if ((reconstructed || b->request->tracking_policy || b->request->fitting ||
             b->request->desired || facts.spacing) &&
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
            TRY(litryn_compose_prepared_measure(c->prepared));
        }
    }
    return LITRYN_OK;
}

static litryn_result prepared_facts(builder *b, candidate *c, size_t start, size_t segment_start,
                                    const litryn_compose_prefix *prefix, evaluated *out)
{
    bool reconstructed =
        !c->authored && c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
        b->breaks.opportunities[c->line.source_index].safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE &&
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
    if (p.empty)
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
    TRY(fragment_facts(b, start, p.left_start, false, 0, p.left_advance, false, &ending,
                       &result.facts[0], &eligible, &retained));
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
    TRY(expansion_facts(b, start, retained, NULL, c->prepared, &result));
    TRY(litryn_compose_prepared_prefix(c->prepared, &result.composed.prefix));
    ++w->prepared_reuse_edges;
    *out = result;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_prefix_facts(builder *b, candidate *c, size_t start,
                                            size_t segment_start, litryn_compose_prefix *prefix,
                                            evaluated *out)
{
    if (!prefix || (b->request->fitting && c->terminal &&
                    c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
                    b->breaks.opportunities[c->line.source_index].separator_length))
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
    if (!original && (!incoming.visible || incoming.spacing))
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
        b->breaks.opportunities[c->line.source_index].safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE &&
        b->options.reconstructed_spacing_intrinsic;
    size_t middle_end = c->line.visible_end;
    litryn_layout_unit left = 0;
    litryn_layout_unit left_suppression = 0;
    tracked_pieces pieces = {.before = &incoming.tracking,
                             .original = original,
                             .original_start = incoming.logical_start};
    litryn_compose_cluster_view piece_view = {0};
    if (!original && b->request->desired)
    {
        litryn_compose_prefix_clusters(prefix, &piece_view);
        pieces.before_side = indexed_side(b, &piece_view);
    }
    litryn_fixed_tracking_span left_tracking = {0};
    litryn_layout_unit patch_stretch = 0;
    litryn_layout_unit patch_shrink = 0;
    evaluated result = {.compact_prefix = true};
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
        pieces.after = &left_tracking;
        if (b->request->desired)
        {
            litryn_compose_prepared_clusters(c->prepared, &piece_view);
            pieces.after_side = indexed_side(b, &piece_view);
        }
    }
    else
    {
        ordinary = &b->breaks.opportunities[c->line.source_index];
        if (ordinary->safety != LITRYN_LINEBREAK_SHAPE_SAFE)
        {
            return LITRYN_OK;
        }
    }
    bool eligible;
    size_t retained = 0;
    TRY(fragment_facts(b, incoming.logical_end, middle_end,
                       !discretionary && !reconstructed && c->line.end == LITRYN_LINEFLOW_SOFT_WRAP,
                       incoming.natural_advance, left, true, &pieces, &result.facts[0], &eligible,
                       &retained));
    if (!eligible)
    {
        ++w->compact_prefix_fallback_spacing;
        return LITRYN_OK;
    }
    TRY(add(result.facts[0].effective_natural_advance, -left_suppression,
            &result.facts[0].effective_natural_advance));
    TRY(add(result.facts[0].total_stretch, patch_stretch, &result.facts[0].total_stretch));
    TRY(add(result.facts[0].total_shrink, patch_shrink, &result.facts[0].total_shrink));
    if (original)
    {
        litryn_justification_line prefix_facts;
        size_t prefix_retained;
        /* The incoming patch's own width, which lacks its letter spacing. */
        TRY(fragment_facts(b, start, incoming.logical_end, false, 0, 0, true, NULL, &prefix_facts,
                           &eligible, &prefix_retained));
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
    if (original && b->request->expansion_policy &&
        result.lines[0].end == LITRYN_LINEFLOW_SOFT_WRAP)
    {
        expansion_query query = {.b = b, .line = &result.expansion[0], .valid = true};
        TRY(litryn_flow_visit_fragments(b->fast->flow, start, incoming.logical_end,
                                        expansion_fragment, &query));
        if (!query.valid)
        {
            result.usable = false;
            *out = result;
            return LITRYN_OK;
        }
    }
    TRY(expansion_facts(b, incoming.logical_end, retained, original ? NULL : prefix,
                        result.prepared, &result));
    if (original)
    {
        result.expansion_range.start = start;
        ++w->prefix_identity_reuses;
    }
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
    return !b->fast || (!litryn_flow_tracking_negative(b->fast->flow) &&
                        !litryn_flow_desired_negative(b->fast->flow));
}

litryn_result litryn_optimizer_fast_select(builder *b, const state *s)
{
    if (s->prepared)
    {
        prepared_selection selected = {
            .line = b->result->lines.length - 1, .boundary = s->prepared, .use = s->prepared_use};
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
        b->fast->selected.length = selected;
    }
}

litryn_result litryn_optimizer_prepared_verify(builder *b)
{
    if (!b->fast)
    {
        return LITRYN_OK;
    }
    const prepared_selection *selected = b->fast->selected.data;
    const litryn_line_plan_line *plan = b->result->plan.data;
    for (size_t i = 0; i < b->fast->selected.length; ++i)
    {
        bool matches = false;
        litryn_compose_prepared_facts facts;
        litryn_compose_prepared_get(selected[i].boundary, &facts);
        if (facts.reconstruction)
        {
            ++b->report.interactive.reconstruction_verifications;
            litryn_optimizer_reuse_verified(b, selected[i].line);
            TRY(litryn_optimizer_charge(b, LITRYN_PARAGRAPH_WORK_MATERIALIZATIONS));
        }
        ++b->report.interactive.selected_certificate_verifications;
        TRY(litryn_compose_prepared_verify(
            b->evaluator, selected[i].boundary, &plan[selected[i].line], selected[i].use,
            b->request->discretionary_policy, b->request->discretionary_user, &matches));
        if (!matches)
        {
            ++b->report.interactive.certificate_mismatches;
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_fast_verify(builder *b, const litryn_justification_view *v)
{
    if (!b->fast)
    {
        return LITRYN_OK;
    }
    litryn_line_compose_view composed;
    TRY(litryn_line_compose_get(b->result->composition, &composed));
    const bool *selected = b->result->fast_lines.data;
    litryn_justification_reader reader = {.view = v};
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_spacing_opportunity opportunity =
            litryn_justification_opportunity_at(&reader, i);
        const litryn_spacing_opportunity *o = &opportunity;
        if (!selected[o->line] || o->line_end_suppressed)
        {
            continue;
        }
        const litryn_line_compose_cluster *c = &composed.clusters[o->cluster];
        size_t index = litryn_flow_cluster_lower(b->fast->flow, c->logical_start);
        const space_point *point = index < b->text.cluster_count ? SPACE_AT(b, index) : NULL;
        if (!point)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A selected fast line's paragraph searched. */
        }
        const litryn_spacing_capacity *p = &point->capacity;
        if (p->adjustable != o->adjustable || p->stretch != o->stretch || p->shrink != o->shrink)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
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
 * admitted/charged states. With no incoming reconstruction prefix and no
 * history-dependent penalties, every outgoing edge has identical future facts
 * and increments. Keep all stored states (and their stable indices) for replay;
 * only the active expansion is represented by its best ordered predecessor.
 * A componentwise ceiling preserves checked-arithmetic refusal on losing paths.
 * Nonzero history costs, adjustment environments (including inactive controls),
 * varying placement and transformed
 * prefixes retain their existing traversal and independent work controls. */
static active_group frontier(builder *b, active_group group)
{
    const litryn_paragraph_scoring *cost = &b->request->scoring;
    if (group.count < 2 || b->request->line_measure_count || b->request->expansion_policy ||
        b->request->tracking_policy || b->request->fitting || b->options.expansion_intrinsic ||
        b->options.tracking_intrinsic || b->options.fitting_intrinsic ||
        (b->request->flow && !b->forced_capture) || cost->adjacent_fitness_demerits ||
        cost->double_discretionary_demerits || cost->final_discretionary_demerits)
    {
        return group;
    }
    const state *states = b->states.data;
    group.best = group.first;
    for (size_t i = group.first; i < group.first + group.count; ++i)
    {
        if (states[i].prefix)
        {
            return group;
        }
        state value = states[i];
        state best = states[group.best];
        /* The next edge's tie is the predecessor's state index, not its parent. */
        value.predecessor = i;
        best.predecessor = group.best;
        if (litryn_optimizer_better(&value, &best))
        {
            group.best = i;
        }
        if (states[i].score > group.score)
        {
            group.score = states[i].score;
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
    group.guard = group.score != best->score || group.overflow != best->overflow ||
                  group.automatic != best->automatic ||
                  group.discretionaries != best->discretionaries || group.lines != best->lines;
    group.folded = !group.guard || group.count > 2;
    return group;
}

/* Fit-first ranks summed overflow before everything else, and overflow is additive
 * and independent of adjustment history. Splitting an overfull line at a legal
 * break therefore strictly lowers a complete path's rank (PARAGRAPH_OPTIMIZATION,
 * "Width retirement"). Adjustment environments and optical targets change that
 * inequality and keep their complete traversal. */
static bool retirement_applies(const builder *b)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    return !b->options.complete_traversal && q->selection == LITRYN_PARAGRAPH_SELECTION_FIT_FIRST &&
           !q->expansion_policy && !q->tracking_policy && !q->fitting &&
           b->body_measure > RETIREMENT_MARGIN && b->first_measure > RETIREMENT_MARGIN &&
           litryn_optimizer_fast_widening(b);
}

/* The exchange midpoint: a shape-safe soft base break whose suppressed spaces
 * cannot compress below zero, so the joined line is at least as wide as its parts. */
static bool retirement_midpoint(const builder *b, const candidate *c, const evaluated *edge)
{
    if (c->mandatory || c->authored || c->line.source != LITRYN_LINE_PLAN_BASE_OPPORTUNITY ||
        c->line.end != LITRYN_LINEFLOW_SOFT_WRAP || !edge->fast || edge->prepared ||
        edge->count != 1 ||
        b->breaks.opportunities[c->line.source_index].safety != LITRYN_LINEBREAK_SHAPE_SAFE)
    {
        return false;
    }
    const size_t last = litryn_flow_cluster_lower(b->fast->flow, c->line.visible_end);
    const space_point *at_last = last ? SPACE_AT(b, last - 1) : NULL;
    if (!at_last)
    {
        return false;
    }
    const litryn_justification_line *f = &edge->facts[0];
    const size_t kept = litryn_flow_cluster_lower(b->fast->flow, at_last->suffix);
    const space_point *at_kept = last > kept ? SPACE_AT(b, kept) : NULL;
    if (last > kept && !at_kept)
    {
        return false;
    }
    const litryn_layout_unit shrink =
        last > kept ? at_last->shrink_after - at_kept->shrink_before : 0;
    return f->natural_advance - f->effective_natural_advance >= shrink;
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

/* A midpoint's own edge discharges every exchange through it at this destination:
 * it is legal, its line fits within the exchange inequality, and the longer line
 * holds strictly more compressed material. A certified refusal refuses the longer
 * line too. A line starting inside a certified LEFT patch is composed exactly, yet
 * every retired start lies before that patch and reuses it; the longer line then
 * replaces the midpoint's tail by the patch, which must be strictly wider. */
static litryn_result retirement_discharged(const builder *b, const candidate *c, size_t start,
                                           size_t retired_start, const evaluated *edge, bool *out)
{
    const litryn_justification_line *f = &edge->facts[0];
    const litryn_layout_unit compressed = f->effective_natural_advance - f->total_shrink;
    *out = false;
    if (edge->fast)
    {
        *out = !edge->usable || compressed >= RETIREMENT_MARGIN;
        return LITRYN_OK;
    }
    /* The patch's gain below counts no desired spacing (LANGUAGE_12 §6): with some, the segment
     * restarts complete. */
    if (!edge->usable || !c->prepared || compressed > b->search_measure ||
        litryn_flow_desired_any(b->fast->flow))
    {
        return LITRYN_OK;
    }
    litryn_compose_prepared_facts p;
    litryn_compose_prepared_get(c->prepared, &p);
    litryn_layout_unit stretch = 0;
    litryn_layout_unit shrink = 0;
    if (!p.certified || p.unavailable || p.empty || p.left_start <= retired_start ||
        (p.spacing && !prepared_spacing((builder *)b, c->prepared, &stretch, &shrink)))
    {
        return LITRYN_OK;
    }
    const size_t index = litryn_flow_cluster_lower(b->fast->flow, start);
    const space_point *before = index ? SPACE_AT(b, index - 1) : NULL;
    if (!before)
    {
        return LITRYN_OK;
    }
    const size_t tail = before->suffix;
    litryn_layout_unit gained = p.left_advance - p.left_suppression - shrink;
    litryn_layout_unit piece = 0;
    bool valid = false;
    TRY(compressed_range(b, p.left_start < tail ? p.left_start : tail,
                         p.left_start < tail ? tail : p.left_start, &piece, &valid));
    /* Fixed letter spacing (LANGUAGE_12 §6), here only ever positive (litryn_optimizer_fast_
     * widening): the patch ends the longer line, so its last tracked cluster takes none; a piece
     * taken away counts all of its spacing, one added all but its last, so the gain is never
     * overstated. */
    litryn_fixed_tracking_span span;
    TRY(litryn_flow_tracking_span(
        b->fast->flow,
        litryn_flow_cluster_lower(b->fast->flow, p.left_start < tail ? p.left_start : tail),
        litryn_flow_cluster_lower(b->fast->flow, p.left_start < tail ? tail : p.left_start),
        &span));
    TRY(add(gained, p.left_tracking.sum - p.left_tracking.last, &gained));
    TRY(add(piece, p.left_start < tail ? span.sum : span.sum - span.last, &piece));
    gained += p.left_start < tail ? -piece : piece;
    *out = valid && gained >= RETIREMENT_MARGIN;
    return LITRYN_OK;
}

/* Separate active-group traversal; source groups are retained in creation order.
 * An overfull edge to a retirement midpoint retires that predecessor group for every
 * later destination. Each still-active midpoint's own edge discharges the exchange
 * at that destination; an edge that cannot do so restarts the segment with complete
 * traversal. A restart keeps all consumed allowance and prepared boundaries.
 * A complete mandatory-segment score permits strict nonnegative-score pruning
 * only at its endpoint. */
static litryn_result search_segment(builder *b, size_t first, size_t last, size_t start,
                                    const state *summary,
                                    litryn_paragraph_optimizer_paragraph *paragraph, bool retire,
                                    bool *restart)
{
    litryn_optimizer_clear_states(b);
    litryn_vector_clear(&b->fast->active);
    state root = {.predecessor = SIZE_MAX,
                  .candidate = SIZE_MAX,
                  .score = summary->score,
                  .overflow = summary->overflow,
                  .automatic = summary->automatic,
                  .discretionaries = summary->discretionaries,
                  .lines = summary->lines,
                  .fitness = LITRYN_PARAGRAPH_DECENT};
    TRY(litryn_optimizer_charge(b, LITRYN_PARAGRAPH_WORK_STATES));
    TRY(litryn_vector_append(&b->states, &root, 1));
    ++b->report.work.states;
    active_group group = {.byte = start, .first = 0, .count = 1};
    TRY(litryn_vector_append(&b->fast->active, &group, 1));
    candidate *candidates = b->candidates.data;
    size_t segment_end = candidates[last].line.visible_end;
    bool bounded = false;
    litryn_u64 bound = 0;
    litryn_u64 overflow_bound = 0;
    size_t retired = 0;
    size_t retired_start = 0;
    for (size_t ci = first; ci <= last; ++ci)
    {
        candidate *c = &candidates[ci];
        c->first_state = b->states.length;
        c->state_count = 0;
        active_group *groups = b->fast->active.data;
        const size_t active = b->fast->active.length;
        size_t kept = 0;
        bool midpoint = false;
        b->report.interactive.width_skipped_edges += retired;
        for (size_t gi = 0; gi < active; ++gi)
        {
            group = groups[gi];
            bool overfull = retire && ci != last;
            evaluated edge = {0};
            const litryn_compose_prefix *cached = NULL;
            bool have = false;
            /* The terminal endpoint retains its original bound-pruning order,
             * including which losing paths are inspected for arithmetic errors. */
            const bool folded = group.folded && ci != last;
            for (size_t entry = 0; entry < (folded ? 1 : group.count); ++entry)
            {
                const size_t j = folded ? group.best : group.first + entry;
                litryn_result admission = litryn_optimizer_charge(b, LITRYN_PARAGRAPH_WORK_EDGES);
                if (admission != LITRYN_OK)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    return admission;
                }
                /* Read in place: only admission below appends a state (and may move them). */
                const state *previous = &((const state *)b->states.data)[j];
                ++b->report.work.edges;
                b->report.line_start = group.byte;
                b->report.boundary = c->line.consumed_boundary;
                bool automatic = c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
                if ((previous->prefix &&
                     litryn_compose_prefix_end(previous->prefix) > c->line.visible_end) ||
                    (automatic && (c->line.word_start < start || c->line.word_start > segment_end ||
                                   c->line.word_length > segment_end - c->line.word_start)))
                {
                    ++b->report.work.refused_edges;
                    overfull = false;
                    continue;
                }
                if (!have || !litryn_optimizer_same_evaluation_prefix(cached, previous->prefix,
                                                                      edge.compact_prefix))
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    edge = (evaluated){0};
                    /* A first indent (LANGUAGE_12 §4) sets the measure of the one line from the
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
                    TRY(retirement_discharged(b, c, group.byte, retired_start, &edge, &discharged));
                }
                if (!discharged)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    ++b->report.interactive.width_restarts;
                    *restart = true;
                    return LITRYN_OK;
                }
                if (!edge.usable)
                {
                    ++b->report.work.refused_edges;
                    overfull = false;
                    continue;
                }
                /* The bound prunes scoring only after required policy inspection.
                 * Even a losing edge can return a fatal operational error. */
                if (ci == last && bounded &&
                    (previous->overflow > overflow_bound ||
                     (previous->overflow == overflow_bound && previous->score > bound)))
                {
                    ++b->report.interactive.bound_prunes;
                    continue;
                }
                if (folded && group.guard)
                {
                    litryn_result guarded = litryn_optimizer_charge(b, LITRYN_PARAGRAPH_WORK_EDGES);
                    if (guarded == LITRYN_OK)
                    {
                        ++b->report.work.edges;
                        state ceiling = {.score = group.score,
                                         .overflow = group.overflow,
                                         .automatic = group.automatic,
                                         .discretionaries = group.discretionaries,
                                         .lines = group.lines};
                        for (size_t k = 0; k < edge.count && k < 2 && guarded == LITRYN_OK; ++k)
                        {
                            guarded = litryn_optimizer_score_line(
                                b, c, &edge.facts[k], &edge.lines[k], &edge.expansion[k],
                                &edge.tracking[k], &ceiling, k);
                        }
                    }
                    if (guarded != LITRYN_OK)
                    {
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        return guarded;
                    }
                }
                state next = {.predecessor = j,
                              .candidate = ci,
                              .score = previous->score,
                              .overflow = previous->overflow,
                              .automatic = previous->automatic,
                              .discretionaries = previous->discretionaries,
                              .lines = previous->lines,
                              .fitness = previous->fitness,
                              .discretionary = previous->discretionary,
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
                overfull = overfull && status == LITRYN_OK && next.records[0].overflow != 0 &&
                           retirement_midpoint(b, c, &edge);
                if (status == LITRYN_OK)
                {
                    status = litryn_optimizer_admit(b, c, &next);
                }
                if (status != LITRYN_OK)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    return status;
                }
                if (ci == last && (!bounded || next.overflow < overflow_bound ||
                                   (next.overflow == overflow_bound && next.score < bound)))
                {
                    bounded = true;
                    bound = next.score;
                    overflow_bound = next.overflow;
                }
            }
            litryn_compose_prefix_destroy(edge.composed.prefix);
            if (overfull)
            {
                TRY(litryn_optimizer_charge(b, LITRYN_PARAGRAPH_WORK_EDGES));
                ++b->report.work.edges;
                ++b->report.interactive.width_retired_groups;
                ++retired;
                retired_start = group.byte;
                midpoint = true;
            }
            else
            {
                groups[kept++] = group;
            }
        }
        b->fast->active.length = kept;
        litryn_optimizer_order_states(b, c);
        group = (active_group){.byte = c->line.consumed_boundary,
                               .first = c->first_state,
                               .count = c->state_count,
                               .midpoint = midpoint};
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

static litryn_result segment(builder *b, size_t first, size_t last, size_t start, state *summary,
                             litryn_paragraph_optimizer_paragraph *paragraph)
{
    /* A flow search selects over physical placement in the exact traversal. */
    if (!b->fast || (b->request->flow && !b->forced_capture))
    {
        return litryn_optimizer_exact_segment(b, first, last, start, summary, paragraph);
    }
    bool restart = false;
    TRY(search_segment(b, first, last, start, summary, paragraph, retirement_applies(b), &restart));
    if (restart)
    {
        TRY(search_segment(b, first, last, start, summary, paragraph, false, &restart));
    }
    return b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY
               ? litryn_optimizer_finish_segment(b, last, summary)
               : LITRYN_OK;
}

litryn_result litryn_paragraph_optimizer_build_interactive(
    litryn_allocator allocator, const litryn_paragraph_optimizer_request *request,
    const litryn_paragraph_interactive_options *options, litryn_paragraph_optimizer_report *out)
{
    return litryn_optimizer_build_common(allocator, request, options, true, segment, out, NULL,
                                         NULL);
}

litryn_result litryn_optimizer_expansion_verify(builder *b, const litryn_font_expansion_view *v)
{
    if (!b->fast || !b->fast->expansion.length)
    {
        return LITRYN_OK;
    }
    litryn_line_compose_view composed;
    TRY(litryn_line_compose_get(b->result->composition, &composed));
    const bool *fast = b->result->fast_lines.data;
    const litryn_optimizer_range *ranges = b->result->expansion_ranges.data;
    const litryn_font_expansion_intrinsic_certificate *certificates = b->fast->expansion.data;
    litryn_font_expansion_reader reader = {.view = v};
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_font_expansion_opportunity opportunity =
            litryn_font_expansion_opportunity_at(&reader, i);
        const litryn_font_expansion_opportunity *o = &opportunity;
        if (!fast[o->line] || o->origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL)
        {
            continue;
        }
        const litryn_line_compose_cluster *first = &composed.clusters[o->first_cluster];
        const litryn_line_compose_cluster *last =
            &composed.clusters[o->first_cluster + o->cluster_count - 1];
        litryn_optimizer_range range = ranges[o->line];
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
        size_t run = b->text.clusters[cluster].run;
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
    const bool *fast = b->result->fast_lines.data;
    litryn_line_compose_view composed;
    TRY(litryn_line_compose_get(b->result->composition, &composed));
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_tracking_opportunity *o = &v->opportunities[i];
        if (!fast[o->line])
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
        TRY(tracking_pair(b, composed.lines[o->line].paragraph, sides[0], sides[1], &cert));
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
