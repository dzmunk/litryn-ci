#include "integer_ratio.h"
#include "paragraph_fast.h"
#include "typesetting_rows.h"

typedef litryn_optimizer_builder builder;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The facts of one cluster. A kept row packs the flags and just the nonzero capacities.
 * Positions and running totals belong to a reading of the row in a particular paragraph. */
enum
{
    SPACE_ORDINARY = 1u,
    SPACE_DISCARDED = 2u,
    SPACE_WHOLE = 4u,
    SPACE_BARRIER = 8u,
    SPACE_EMBEDDED = 16u,
    SPACE_NEGATIVE = 32u,
    SPACE_BAD = 64u,
    SPACE_INVALID_UNSUPPRESSED = 128u,
    SPACE_INVALID_SUPPRESSED = 256u,
    SPACE_CAPACITY = 512u,
    SPACE_GAP = 1024u,
    SPACE_PAIR_BAD = 2048u,
    SPACE_PAIR_CHANGE = 4096u,
    SPACE_RESETS = 8192u,  /* At a line's end L1 gives it the paragraph's level, */
    SPACE_FOLLOWS = 16384u /* and this one where the cluster before it is given that. */
};

typedef struct space_sum
{
    litryn_layout_unit stretch, shrink;
    size_t bad, unsuppressed, suppressed, negative, invalid, based, keeps, trailing;
    size_t resets; /* How many of the last clusters L1 resets in a line that ends here. */
    tracking_point pairs;
    bool reset;
    litryn_layout_unit head_stretch, head_shrink;
} space_sum;

typedef struct row_value
{
    size_t cluster;
    litryn_spacing_capacity capacity;
} row_value;

typedef struct pair_value
{
    litryn_u64 stretch, shrink;
} pair_value;

typedef struct space_row
{
    litryn_allocator allocator;
    size_t references, size, count, capacities, changes;
    space_sum sum;
    litryn_layout_unit fall, widest;
    bool bounded;
    row_value values[]; /* Then changes pair_values and count litryn_u16 flags. */
} space_row;

typedef struct space_place
{
    const space_row *row;
    space_sum before;
    size_t first;
    bool read;
} space_place;

/* Each contiguous ordinary space contributes one byte to the trailing suffix. */
static void extend_point(space_sum *sum, size_t i, litryn_u16 flags, litryn_spacing_capacity value,
                         size_t logical, space_point *out)
{
    if (flags & SPACE_BARRIER)
    {
        if (!sum->reset)
        {
            sum->head_stretch = sum->stretch;
            sum->head_shrink = sum->shrink;
        }
        sum->stretch = sum->shrink = 0;
        sum->bad = sum->unsuppressed = sum->suppressed = sum->trailing = 0;
        sum->reset = true;
    }
    if (flags & SPACE_NEGATIVE)
    {
        sum->negative = i + 1;
    }
    if ((flags & SPACE_EMBEDDED) || !(flags & SPACE_WHOLE))
    {
        sum->invalid = i + 1;
    }
    if (!(flags & SPACE_EMBEDDED))
    {
        sum->based = i + 1;
    }
    if (flags & (SPACE_RESETS | SPACE_FOLLOWS))
    {
        sum->resets += (flags & SPACE_RESETS) || sum->resets;
    }
    else
    {
        sum->keeps = i + 1;
        sum->resets = 0;
    }
    if (flags & SPACE_GAP)
    {
        sum->trailing = 0;
    }
    const bool ordinary = (flags & SPACE_ORDINARY) != 0;
    *out = (space_point){.stretch_before = sum->stretch,
                         .shrink_before = sum->shrink,
                         .bad_before = sum->bad,
                         .unsuppressed_before = sum->unsuppressed,
                         .suppressed_before = sum->suppressed,
                         .negative = sum->negative,
                         .invalid = sum->invalid,
                         .based = sum->based,
                         .keeps = sum->keeps,
                         .reset = i + 1 - sum->resets,
                         .suffix = logical - (ordinary ? sum->trailing : 0),
                         .ordinary = ordinary,
                         .discarded = (flags & SPACE_DISCARDED) != 0,
                         .whole = (flags & SPACE_WHOLE) != 0,
                         .barrier = (flags & SPACE_BARRIER) != 0,
                         .capacity = value};
    sum->trailing = ordinary ? sum->trailing + 1 : 0;
    /* Checked when the row and its bases were made. */
    sum->stretch += value.stretch;
    sum->shrink += value.shrink;
    sum->bad += (flags & SPACE_BAD) != 0;
    sum->unsuppressed += (flags & SPACE_INVALID_UNSUPPRESSED) != 0;
    sum->suppressed += (flags & SPACE_INVALID_SUPPRESSED) != 0;
    out->stretch_after = sum->stretch;
    out->shrink_after = sum->shrink;
    out->bad_after = sum->bad;
    out->unsuppressed_after = sum->unsuppressed;
    out->suppressed_after = sum->suppressed;
}

static const pair_value *row_pairs(const space_row *r)
{
    return (const pair_value *)(const void *)(r->values + r->capacities);
}

static const litryn_u16 *row_flags(const space_row *r)
{
    return (const litryn_u16 *)(const void *)(row_pairs(r) + r->changes);
}

static litryn_result add_pairs(tracking_point *sum, tracking_point a)
{
    TRY(tracking_total_add(&sum->stretch, a.stretch));
    TRY(tracking_total_add(&sum->shrink, a.shrink));
    sum->uncertified += a.uncertified;
    return LITRYN_OK;
}

static tracking_point pair_point(pair_value v, bool bad)
{
    return (tracking_point){.stretch.low = v.stretch, .shrink.low = v.shrink, .uncertified = bad};
}

/* The contribution of the pair ending at i. An invalid cluster or forced
 * break prevents certifying this pair, independently of any prefix totals. */
static litryn_result measure_pair(builder *b, original_cursor *cursor, size_t i, bool rtl,
                                  bool eligible, tracking_point *out)
{
    litryn_tracking_intrinsic_certificate cert = {0};
    if (eligible)
    {
        TRY(litryn_optimizer_original_pair(b, i, rtl, cursor, &cert));
    }
    const pair_value v = {(litryn_u64)cert.capacity.stretch, (litryn_u64)cert.capacity.shrink};
    *out = pair_point(v, !cert.certified);
    return LITRYN_OK;
}

/* Expand each row at most once, on its first read by the search. */
void litryn_optimizer_read_points(const builder *b, size_t i)
{
    litryn_optimizer_fast_index *f = b->fast;
    const size_t k = litryn_blocks_find(b->text.rows, LITRYN_TYPESETTING_CLUSTERS, i) - f->row;
    space_place *at = &f->places[k];
    const space_row *r = at->row;
    f->from = at->first;
    f->to = at->first + r->count;
    if (at->read)
    {
        return;
    }
    at->read = true;
    space_sum sum = at->before;
    const litryn_u16 *flags = row_flags(r);
    const row_value *value = r->values;
    const pair_value *pairs = row_pairs(r);
    pair_value current = {0};
    litryn_typesetting_reader clusters =
        litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_CLUSTERS);
    for (size_t j = 0; j < r->count; ++j)
    {
        const size_t index = at->first + j;
        const size_t logical = flags[j] & (SPACE_ORDINARY | SPACE_DISCARDED)
                                   ? litryn_typesetting_cluster_in(
                                         litryn_typesetting_reader_piece(&clusters, index), index)
                                         .logical_start
                                   : 0;
        const litryn_spacing_capacity c =
            flags[j] & SPACE_CAPACITY ? (value++)->capacity : (litryn_spacing_capacity){0};
        extend_point(&sum, index, flags[j], c, logical, &f->entries[index - f->first]);
        if (f->pairs)
        {
            if (flags[j] & SPACE_PAIR_CHANGE)
            {
                current = *pairs++;
            }
            /* Checked when forming the row and its bases. */
            (void)add_pairs(&sum.pairs, pair_point(current, (flags[j] & SPACE_PAIR_BAD) != 0));
            f->pairs[index - f->first] = sum.pairs;
        }
    }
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

static bool same_spacing_certificate(const litryn_spacing_intrinsic_certificate *a,
                                     const litryn_spacing_intrinsic_certificate *z)
{
    return a->unsuppressed_valid == z->unsuppressed_valid &&
           a->suppressed_valid == z->suppressed_valid &&
           a->capacity.adjustable == z->capacity.adjustable &&
           a->capacity.stretch == z->capacity.stretch && a->capacity.shrink == z->capacity.shrink;
}

/* What L1 (UAX #9) does with a cluster, its characters from `first` on, in a line that ends after
 * it: one of several resets as its first does and keeps its level as any of them does. False where
 * L1 parts it, `embedded` at another level than its paragraph's, or it parts the text before it
 * from the line's end (a tab, whose lines are composed). */
static bool cluster_end(const builder *b, size_t first, const litryn_typesetting_scalar *s,
                        const litryn_typesetting_cluster *c, bool embedded,
                        litryn_typesetting_line_end *out)
{
    *out = litryn_typesetting_line_end_of(s->value);
    bool parted = *out == LITRYN_TYPESETTING_END_PARTS;
    const size_t end = (size_t)c->logical_start + c->logical_length;
    for (size_t at = c->logical_start + s->logical_length; at < end && !parted;)
    {
        const litryn_typesetting_scalar next = litryn_typesetting_scalar_at(&b->text, ++first);
        const litryn_typesetting_line_end ends = litryn_typesetting_line_end_of(next.value);
        if (ends == LITRYN_TYPESETTING_END_KEEPS)
        {
            *out = ends;
        }
        parted = ends == LITRYN_TYPESETTING_END_PARTS ||
                 (ends == LITRYN_TYPESETTING_END_RESETS && embedded);
        at += next.logical_length;
    }
    return !parted;
}

typedef struct edge_checks
{
    size_t end;
    size_t widest;
    litryn_u64 magnitude;
} edge_checks;

/* The widest original cluster bounds what an edge may hang (dead_start, short_lines_of). Within
 * a run one scale applies, so measure its greatest absolute design advance once, with the same
 * rounding as the candidate. An object forms a run of its own. */
static litryn_result check_widest(builder *b, edge_checks *checks, size_t i,
                                  const litryn_typesetting_run_view *r, int64_t design)
{
    const litryn_u64 amount = design < 0 ? 0 - (litryn_u64)design : (litryn_u64)design;
    if (checks->widest == SIZE_MAX || amount > checks->magnitude)
    {
        checks->magnitude = amount;
        checks->widest = i;
    }
    if (i + 1 == checks->end || i + 1 == r->first_cluster + r->cluster_count)
    {
        const size_t k = checks->widest;
        const litryn_typesetting_cluster at = litryn_typesetting_cluster_at(&b->text, k);
        litryn_shaped_fragment widest = {0};
        TRY(litryn_flow_visit_found(b->fast->flow, at.logical_start, k,
                                    at.logical_start + at.logical_length, k + 1, tracking_geometry,
                                    &widest));
        if (widest.base_advance > b->fast->widest)
        {
            b->fast->widest = widest.base_advance;
        }
        checks->widest = SIZE_MAX;
    }
    return LITRYN_OK;
}

static litryn_result check_space(builder *b, const litryn_typesetting_cluster *c,
                                 const litryn_typesetting_run_view *r, litryn_spacing_space kind,
                                 int64_t design, unsigned char base,
                                 litryn_spacing_intrinsic_certificate *certificate, bool *certified)
{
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
    TRY(b->intrinsic(b->intrinsic_user, &q, certificate));
    /* L1 resets whitespace ending a line to the paragraph's level, so a space embedded
     * at another level (text against its paragraph's direction) stands at either:
     * it is certified when its policy answers the same at both. */
    if (r->record->level != base)
    {
        litryn_spacing_intrinsic_request reset = q;
        reset.level = base;
        reset.direction = base & 1U ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
        litryn_spacing_intrinsic_certificate at_base = {0};
        ++b->report.interactive.intrinsic_calls;
        TRY(b->intrinsic(b->intrinsic_user, &reset, &at_base));
        *certified = same_spacing_certificate(certificate, &at_base);
    }
    if (!litryn_spacing_capacity_valid(certificate->capacity) ||
        (!certificate->unsuppressed_valid &&
         (certificate->capacity.adjustable || certificate->capacity.stretch ||
          certificate->capacity.shrink)))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        b->report.paragraph = r->paragraph;
        b->report.boundary = c->logical_start;
    }
    return LITRYN_OK;
}

/* Every cluster advances by at least zero. A run's measured advance is at least the sum
 * of its clusters' advances rounded down. Applying the run's retained fraction after
 * maximum glyph shrink and rounding down also preserves that inequality. So the compressed
 * width of ANY slice can fall only by the sum of the excesses of word shrink over those
 * floors. A box has its measured width and no glyph scaling. */
static litryn_result space_fall(builder *b, size_t i, const litryn_typesetting_cluster *c,
                                const litryn_typesetting_run *run, int64_t design,
                                litryn_layout_unit shrink)
{
    litryn_optimizer_fast_index *f = b->fast;
    litryn_layout_unit floor;
    if (run->object)
    {
        TRY(litryn_flow_measure_found(f->flow, c->logical_start, i,
                                      (size_t)c->logical_start + c->logical_length, i + 1, &floor));
    }
    else
    {
        litryn_layout_unit size;
        TRY(litryn_layout_from_length(run->key.size, &size));
        litryn_u64 whole;
        litryn_u64 remainder;
        TRY(litryn_integer_product_ratio((litryn_u64)design, (litryn_u64)size, run->units_per_em,
                                         &whole, &remainder));
        if (b->request->expansion_policy)
        {
            const litryn_font_expansion_intrinsic_certificate *scales = f->expansion.data;
            const litryn_u32 ppm = scales[c->run].limit.shrink_ppm;
            TRY(litryn_integer_product_ratio(whole, 1000000 - ppm, 1000000, &whole, &remainder));
        }
        if (whole >= (litryn_u64)shrink)
        {
            return LITRYN_OK;
        }
        floor = (litryn_layout_unit)whole;
    }
    if (floor < shrink && add(f->fall, shrink - floor, &f->fall) != LITRYN_OK)
    {
        f->bounded = false;
    }
    return LITRYN_OK;
}

/* Certify an interval once. A row records positions relative to its own start.
 * A paragraph used just for this search writes directly into the search's storage. */
static litryn_result certify_points(builder *b, size_t first, size_t end, space_row *row)
{
    if (first == end)
    {
        return LITRYN_OK;
    }
    litryn_optimizer_fast_index *f = b->fast;
    const size_t paragraph = f->points;
    const size_t logical = litryn_typesetting_cluster_at(&b->text, first).logical_start;
    size_t scalar = litryn_typesetting_scalar_lower(&b->text, logical);
    litryn_linebreak_paragraph opportunity_paragraph = {0};
    size_t opportunity = opportunity_after(
        b,
        first == f->first ? logical
                          : litryn_typesetting_cluster_at(&b->text, first - 1).logical_start,
        &opportunity_paragraph);
    const bool edges = f->originals;
    edge_checks checks = {.widest = SIZE_MAX, .end = end};
    original_cursor cursor = {0};
    pair_value prior_pair = {0};
    const unsigned char level = litryn_typesetting_paragraph_at(&b->text, paragraph).base_level;
    /* Clusters, scalars and glyphs in order: each reader seeks a paragraph's piece once, and each
     * run and each opportunity is read once. */
    litryn_typesetting_run_view run = {.record = NULL};
    size_t run_index = SIZE_MAX;
    litryn_linebreak_opportunity next = {0};
    if (opportunity < b->breaks.opportunity_count)
    {
        next = litryn_linebreak_opportunity_at(&b->breaks, &opportunity_paragraph, opportunity);
    }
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
        if (!run.record || c->run != run_index)
        {
            run_index = c->run;
            run = litryn_typesetting_run_at(&b->text, run_index);
        }
        const litryn_typesetting_run_view *r = &run;
        bool barrier = i == f->first;
        while (opportunity < b->breaks.opportunity_count &&
               next.logical_boundary <= c->logical_start)
        {
            barrier |= next.kind == LITRYN_LINEBREAK_MANDATORY;
            if (++opportunity < b->breaks.opportunity_count)
            {
                next = litryn_linebreak_opportunity_at(&b->breaks, &opportunity_paragraph,
                                                       opportunity);
            }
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
         * bidi line, where the cluster is one character or several of text (a ligature's letters)
         * that L1 does not part: a run, and so a cluster, has one level. Other clusters use the
         * exact evaluator. */
        const bool embedded = r->record->level != level;
        litryn_typesetting_line_end ending = LITRYN_TYPESETTING_END_KEEPS;
        const bool begins = s && s->logical_start == c->logical_start;
        const bool one = begins && s->logical_length == c->logical_length;
        bool certified = one || (begins && litryn_typesetting_cluster_whole(&b->text, scalar, c));
        if (certified && edges && !(one && s->value > 0x20 && s->value < 0x7f))
        {
            certified = cluster_end(b, scalar, s, c, embedded, &ending);
        }
        /* A tab's advance depends on where its line starts: a line holding one is composed. An
         * inline object (LANGUAGE §5) is indexed as its box: its advance the line index's unit
         * for it (lineflow), its height its run's vertical certificate (vertical_index). It is
         * no word space: its capacity is its maths glue's alone (below). */
        certified &= !(c->flags & LITRYN_TYPESETTING_CLUSTER_TAB);
        space_point p = {0};
        unsigned flags = (barrier ? SPACE_BARRIER : 0) | (certified ? SPACE_WHOLE : 0) |
                         (embedded ? SPACE_EMBEDDED : 0);
        if (r->record->object && r->record->math_gap)
        {
            flags |= SPACE_DISCARDED;
        }
        ++b->report.interactive.spacing_clusters;
        const bool space = certified && s->value == 0x20 && c->logical_length == 1;
        int64_t design = 0;
        if (edges || (space && b->request->spacing_policy))
        {
            for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
            {
                const int64_t advance =
                    litryn_typesetting_glyph_in(litryn_typesetting_reader_piece(&glyphs, g), g)
                        .x_advance;
                TRY(add(design, advance, &design));
                if (b->request->fitting)
                {
                    ++b->report.interactive.fitting_glyph_visits;
                    flags |= advance < 0 ? SPACE_NEGATIVE : 0;
                }
            }
        }
        if (edges)
        {
            b->report.interactive.tracking_cluster_queries += b->request->tracking_policy != NULL;
            b->report.interactive.fitting_index_clusters += b->request->fitting != NULL;
            TRY(check_widest(b, &checks, i, r, design));
            flags |= ending == LITRYN_TYPESETTING_END_RESETS    ? SPACE_RESETS
                     : ending == LITRYN_TYPESETTING_END_FOLLOWS ? SPACE_FOLLOWS
                                                                : 0;
        }
        if (space)
        {
            litryn_spacing_space kind;
            TRY(litryn_spacing_original_kind(s, c->logical_start, c->logical_length, &kind));
            p.ordinary = kind == LITRYN_SPACING_ORDINARY_SPACE;
            flags |= p.ordinary ? SPACE_ORDINARY : 0;
            if (p.ordinary && !barrier && (i == first || row->sum.trailing))
            {
                const litryn_typesetting_cluster previous = litryn_typesetting_cluster_in(
                    litryn_typesetting_reader_piece(&clusters, i - 1), i - 1);
                if (previous.logical_start + previous.logical_length != c->logical_start)
                {
                    flags |= SPACE_GAP;
                }
            }
            if (b->request->spacing_policy)
            {
                litryn_spacing_intrinsic_certificate certificate = {0};
                TRY(check_space(b, c, r, kind, design, level, &certificate, &certified));
                if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                {
                    return LITRYN_OK;
                }
                p.capacity = certificate.capacity;
                flags |= !certificate.unsuppressed_valid ? SPACE_INVALID_UNSUPPRESSED : 0;
                flags |= p.ordinary && !certificate.suppressed_valid ? SPACE_INVALID_SUPPRESSED : 0;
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
        f->bounded &= certified;
        if (f->bounded && p.capacity.shrink)
        {
            TRY(space_fall(b, i, c, r->record, design, p.capacity.shrink));
        }
        flags |= !certified ? SPACE_BAD : 0;
        if (p.capacity.adjustable || p.capacity.stretch || p.capacity.shrink)
        {
            flags |= SPACE_CAPACITY;
            ++row->capacities;
        }
        if (!barrier && (p.capacity.stretch > INT64_MAX - row->sum.stretch ||
                         p.capacity.shrink > INT64_MAX - row->sum.shrink))
        {
            return LITRYN_ERROR_LIMIT;
        }
        space_point *point = &f->entries[i - f->first];
        const size_t index = i - (f->places ? first : 0);
        extend_point(&row->sum, index, (litryn_u16)flags, p.capacity, c->logical_start, point);
        if (f->pairs)
        {
            /* The first pair crosses the row boundary. Measure it on placement. */
            tracking_point delta = {0};
            if (i > first)
            {
                TRY(measure_pair(b, &cursor, i, level & 1, !barrier && point->invalid < index,
                                 &delta));
                if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                {
                    return LITRYN_OK;
                }
                TRY(add_pairs(&row->sum.pairs, delta));
                flags |= delta.uncertified ? SPACE_PAIR_BAD : 0;
                if (delta.stretch.low != prior_pair.stretch ||
                    delta.shrink.low != prior_pair.shrink)
                {
                    flags |= SPACE_PAIR_CHANGE;
                    ++row->changes;
                    prior_pair = (pair_value){delta.stretch.low, delta.shrink.low};
                }
            }
            f->pairs[i - f->first] = f->places ? delta : row->sum.pairs;
        }
        point->flags = (litryn_u16)flags;
    }
    return LITRYN_OK;
}

static void space_hold(void *user, const void *record)
{
    (void)user;
    ++((space_row *)record)->references;
}

static void space_drop(void *user, const void *record)
{
    (void)user;
    space_row *row = (space_row *)record;
    if (!--row->references)
    {
        litryn_deallocate(row->allocator, row, row->size, _Alignof(space_row));
    }
}

static const litryn_driver_records space_records = {.hold = space_hold, .drop = space_drop};

static void space_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const space_row *r = chunk->record;
    *shape = r->count;
}

static litryn_result space_equal(void *user, const litryn_driver_chunk *made,
                                 const litryn_driver_chunk *candidate_row, bool *equal)
{
    (void)user;
    const space_row *a = made->record;
    const space_row *z = candidate_row->record;
    *equal = a->count == z->count && a->capacities == z->capacities && a->changes == z->changes &&
             a->sum.pairs.uncertified == z->sum.pairs.uncertified &&
             a->sum.pairs.stretch.low == z->sum.pairs.stretch.low &&
             a->sum.pairs.stretch.high == z->sum.pairs.stretch.high &&
             a->sum.pairs.shrink.low == z->sum.pairs.shrink.low &&
             a->sum.pairs.shrink.high == z->sum.pairs.shrink.high && a->bounded == z->bounded &&
             a->fall == z->fall && a->widest == z->widest && a->sum.reset == z->sum.reset &&
             a->sum.head_stretch == z->sum.head_stretch &&
             a->sum.head_shrink == z->sum.head_shrink && a->sum.negative == z->sum.negative &&
             a->sum.invalid == z->sum.invalid && a->sum.based == z->sum.based &&
             a->sum.keeps == z->sum.keeps && a->sum.resets == z->sum.resets &&
             a->sum.trailing == z->sum.trailing && a->sum.stretch == z->sum.stretch &&
             a->sum.shrink == z->sum.shrink;
    for (size_t i = 0; *equal && i < a->count; ++i)
    {
        *equal = row_flags(a)[i] == row_flags(z)[i];
    }
    for (size_t i = 0; *equal && i < a->capacities; ++i)
    {
        *equal = a->values[i].cluster == z->values[i].cluster &&
                 a->values[i].capacity.adjustable == z->values[i].capacity.adjustable &&
                 a->values[i].capacity.stretch == z->values[i].capacity.stretch &&
                 a->values[i].capacity.shrink == z->values[i].capacity.shrink;
    }
    for (size_t i = 0; *equal && i < a->changes; ++i)
    {
        *equal = row_pairs(a)[i].stretch == row_pairs(z)[i].stretch &&
                 row_pairs(a)[i].shrink == row_pairs(z)[i].shrink;
    }
    return LITRYN_OK;
}

/* Store the local totals and the compact certificates, never their bases in this shaping. */
static litryn_result make_spacing(void *user, litryn_row_writer *writer, size_t first,
                                  size_t length, const void *prefix)
{
    (void)prefix;
    builder *b = user;
    litryn_optimizer_fast_index *f = b->fast;
    for (size_t k = first; k < first + length; ++k)
    {
        const size_t start = f->places[k].first;
        const size_t end = k + 1 == f->rows ? f->end : f->places[k + 1].first;
        space_row local = {.allocator = litryn_optimizer_reuse_allocator(b),
                           .references = 1,
                           .count = end - start};
        f->widest = f->fall = 0;
        f->bounded = f->resumption.bounded;
        TRY(certify_points(b, start, end, &local));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        local.widest = f->widest;
        local.fall = f->fall;
        local.bounded = f->bounded;
        if (local.count > (SIZE_MAX - sizeof(local)) /
                              (sizeof(litryn_u16) + sizeof(row_value) + sizeof(pair_value)))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        local.size = sizeof(local) + local.count * sizeof(litryn_u16) +
                     local.capacities * sizeof(row_value) + local.changes * sizeof(pair_value);
        space_row *r = NULL;
        TRY(litryn_allocate(local.allocator, local.size, _Alignof(space_row), (void **)&r));
        *r = local;
        pair_value *pairs = (pair_value *)(void *)(r->values + r->capacities);
        litryn_u16 *flags = (litryn_u16 *)(void *)(pairs + r->changes);
        size_t used = 0;
        for (size_t i = start; i < end; ++i)
        {
            const space_point *p = &f->entries[i - f->first];
            flags[i - start] = p->flags;
            if (p->flags & SPACE_PAIR_CHANGE)
            {
                const tracking_point *v = &f->pairs[i - f->first];
                *pairs++ = (pair_value){v->stretch.low, v->shrink.low};
            }
            if (p->flags & SPACE_CAPACITY)
            {
                r->values[used++] = (row_value){i - start, p->capacity};
            }
        }
        /* Layout units stay in the record. A size_t need not hold a width. */
        const size_t counts[LITRYN_DRIVER_SPACES] = {
            1, r->count, r->capacities, r->sum.bad, r->sum.unsuppressed, r->sum.suppressed};
        const litryn_result s = litryn_row_emit(writer, r, counts, 0, NULL);
        space_drop(NULL, r);
        TRY(s);
    }
    return LITRYN_OK;
}

static litryn_result advance_sum(space_sum *base, const space_row *r, size_t start)
{
    const space_sum *s = &r->sum;
    base->negative = s->negative ? start + s->negative : base->negative;
    base->invalid = s->invalid ? start + s->invalid : base->invalid;
    base->based = s->based ? start + s->based : base->based;
    base->resets = !s->keeps && base->resets ? base->resets + r->count : s->resets;
    base->keeps = s->keeps ? start + s->keeps : base->keeps;
    if (s->reset)
    {
        if (s->head_stretch > INT64_MAX - base->stretch ||
            s->head_shrink > INT64_MAX - base->shrink)
        {
            return LITRYN_ERROR_LIMIT;
        }
        base->stretch = base->shrink = 0;
        base->bad = base->unsuppressed = base->suppressed = base->trailing = 0;
    }
    TRY(add(base->stretch, s->stretch, &base->stretch));
    TRY(add(base->shrink, s->shrink, &base->shrink));
    base->bad += s->bad;
    base->suppressed += s->suppressed;
    base->unsuppressed += s->unsuppressed;
    if (r->count)
    {
        const bool through = s->trailing == r->count && !(row_flags(r)[0] & SPACE_GAP);
        base->trailing = (through ? base->trailing : 0) + s->trailing;
    }
    return add_pairs(&base->pairs, s->pairs);
}

static litryn_result spacing_rows(builder *b)
{
    litryn_optimizer_fast_index *f = b->fast;
    litryn_optimizer_resumption *x = &f->resumption;
    void *data = NULL;
    TRY(litryn_optimizer_point_storage(f, f->rows, sizeof(space_place), _Alignof(space_place),
                                       &data));
    f->places = data;
    for (size_t i = 0; i < f->rows; ++i)
    {
        size_t bases[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix(b->text.rows, f->row + i, bases);
        f->places[i] = (space_place){.first = bases[LITRYN_TYPESETTING_CLUSTERS]};
    }
    const litryn_row_stage stage = {.scratch = b->result->allocator,
                                    .store = litryn_optimizer_reuse_allocator(b),
                                    .count = f->rows,
                                    .records = &space_records,
                                    .stage = {.user = b,
                                              .shape = space_shape,
                                              .equal = space_equal,
                                              .verify = b->request->reuse_verify},
                                    .make = make_spacing};
    const litryn_layout_unit margin = f->fall;
    litryn_stage_count work = {0};
    litryn_result status = litryn_rows_derive(&stage, x->before, x->after, &work, &x->spacing);
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    TRY(status);
    f->widest = 0;
    f->fall = margin;
    f->bounded = x->bounded;
    space_sum sum = {0};
    original_cursor pairs = {0};
    const bool rtl = litryn_typesetting_paragraph_at(&b->text, f->points).base_level & 1;
    litryn_driver_cursor cursor;
    TRY(litryn_driver_cursor_begin(x->spacing.sequence, 0, &cursor));
    for (size_t i = 0; i < f->rows; ++i)
    {
        litryn_driver_chunk item;
        if (!litryn_driver_cursor_chunk(&cursor, &item))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        space_place *at = &f->places[i];
        const space_row *r = item.record;
        const size_t end = i + 1 == f->rows ? f->end : f->places[i + 1].first;
        if (!r || r->count != end - at->first)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        at->row = r;
        /* Measure only the join, using the current neighbours even on kept rows. */
        if (f->pairs && r->count && at->first > f->first)
        {
            tracking_point delta;
            const bool eligible = sum.invalid < at->first && (row_flags(r)[0] & SPACE_WHOLE) &&
                                  !(row_flags(r)[0] & (SPACE_EMBEDDED | SPACE_BARRIER));
            TRY(measure_pair(b, &pairs, at->first, rtl, eligible, &delta));
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
            TRY(add_pairs(&sum.pairs, delta));
        }
        at->before = sum;
        TRY(advance_sum(&sum, r, at->first));
        if (r->widest > f->widest)
        {
            f->widest = r->widest;
        }
        f->bounded = f->bounded && r->bounded && add(f->fall, r->fall, &f->fall) == LITRYN_OK;
        litryn_driver_cursor_next(&cursor);
    }
    return LITRYN_OK;
}

/* A checkpoint can restore selected lines outside the new search. Keep their row
 * sequence through final verification, including the rows no edge needed to expand. */
void litryn_optimizer_forget_spaces(litryn_optimizer_fast_index *f, size_t from)
{
    const kept_space *k = f->spaces.data;
    while (f->spaces.length > from)
    {
        litryn_driver_sequence_drop(k[--f->spaces.length].sequence);
    }
}

litryn_result litryn_optimizer_keep_spaces(litryn_optimizer_fast_index *f)
{
    if (!f->entries)
    {
        return LITRYN_OK;
    }
    const size_t first = f->first;
    const kept_space *saved = f->spaces.data;
    size_t n = f->spaces.length;
    while (n && saved[n - 1].cluster >= first)
    {
        --n;
    }
    litryn_optimizer_forget_spaces(f, n);
    if (f->resumption.spacing.sequence)
    {
        const kept_space span = {.cluster = first, .sequence = f->resumption.spacing.sequence};
        TRY(litryn_vector_append(&f->spaces, &span, 1));
        litryn_driver_sequence_hold(span.sequence);
        return LITRYN_OK;
    }
    for (size_t i = first; i < f->end; ++i)
    {
        const litryn_spacing_capacity c = f->entries[i - first].capacity;
        if (c.adjustable || c.stretch || c.shrink)
        {
            const kept_space space = {.cluster = i, .capacity = c};
            TRY(litryn_vector_append(&f->spaces, &space, 1));
        }
    }
    return LITRYN_OK;
}

litryn_spacing_capacity litryn_optimizer_kept_space(const litryn_optimizer_fast_index *f,
                                                    size_t index)
{
    const litryn_spacing_capacity none = {0};
    const kept_space *k = f->spaces.data;
    size_t lo = 0;
    size_t hi = f->spaces.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (k[mid].cluster <= index)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo)
    {
        return none;
    }
    k += lo - 1;
    const size_t offset = index - k->cluster;
    if (!k->sequence)
    {
        return !offset ? k->capacity : none;
    }
    litryn_driver_place at = {0};
    if (!litryn_driver_place_of(k->sequence, &at, 1, offset))
    {
        return none;
    }
    const space_row *r = at.record;
    const size_t cluster = offset - at.base[1];
    lo = 0;
    hi = r->capacities;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (r->values[mid].cluster < cluster)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < r->capacities && r->values[lo].cluster == cluster ? r->values[lo].capacity : none;
}

litryn_result litryn_optimizer_index_spaces(builder *b, bool keep)
{
    litryn_optimizer_fast_index *f = b->fast;
    if (keep)
    {
        return spacing_rows(b);
    }
    space_row row = {0};
    return certify_points(b, f->first, f->end, &row);
}
