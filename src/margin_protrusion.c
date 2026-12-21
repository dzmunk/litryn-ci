#include "margin_protrusion.h"
#include "fragment_measure.h"
#include "integer_ratio.h"
#include <litryn/vector.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

struct litryn_margin_protrusion_result
{
    litryn_allocator allocator;
    const litryn_tracking_result *tracking;
    /* The records it holds, numbered as its view numbers them, and the view's pieces: of these
     * and of the results it takes records from, each holding a reference. Its opportunities are
     * counted, not held: their own lines' (`held`) and the view's (`count`). */
    litryn_vector lines, adjustments, pieces;
    size_t held;
    size_t count[LITRYN_MARGIN_PROTRUSION_KINDS]; /* The view's records of each kind. */
    size_t references;
    litryn_u64 origin; /* Its composition's (litryn_line_compose_patch), zero for none. */
};

/* A piece another result holds: this one holds a reference to it. */
static bool foreign(const litryn_margin_protrusion_result *r,
                    const litryn_margin_protrusion_piece *p)
{
    return p->holder != r;
}

typedef struct builder
{
    const litryn_margin_protrusion_request *request;
    litryn_margin_protrusion_result *result;
    litryn_margin_protrusion_report report;
    litryn_tracking_view tracking;
    litryn_font_expansion_view expansion;
    litryn_font_expansion_reader expansion_reader;
    litryn_justification_view spacing;
    litryn_justification_reader spacing_reader;
    litryn_line_compose_view composed;
    litryn_line_compose_patch patch;
    litryn_margin_protrusion_result *previous; /* When the patch is from its composition. */
    litryn_margin_protrusion_view was;         /* The previous result's, when there is one. */
    /* The line being built's number in its paragraph; SIZE_MAX after carried lines, which are not
     * counted. */
    size_t line_in_paragraph;
} builder;

/* Ordinary suppression is one contiguous logical suffix. Validate this invariant
 * once per line; physical visual scans need only a constant-time range test. */
static litryn_result suppression(builder *b, size_t li, size_t *first, size_t *after)
{
    const litryn_justification_line line = litryn_justification_line_at(&b->spacing_reader, li);
    const litryn_justification_line *l = &line;
    *first = SIZE_MAX;
    *after = 0;
    size_t count = 0;
    for (size_t i = 0; i < l->adjustment_count; ++i)
    {
        const litryn_spacing_adjustment adjustment =
            litryn_justification_adjustment_at(&b->spacing_reader, l->first_adjustment + i);
        const litryn_spacing_adjustment *a = &adjustment;
        ++b->report.work.suppression_adjustments_examined;
        if (a->kind != LITRYN_SPACING_LINE_END_SUPPRESSION)
        {
            continue;
        }
        if (!a->cluster_count || a->cluster >= b->composed.cluster_count ||
            a->cluster_count > b->composed.cluster_count - a->cluster)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t end = a->cluster + a->cluster_count;
        if (!count)
        {
            *first = a->cluster;
            *after = end;
        }
        else if (end == *first)
        {
            *first = a->cluster;
        }
        else if (a->cluster == *after)
        {
            *after = end;
        }
        else
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++count;
    }
    return LITRYN_OK;
}

static size_t edge(builder *b, size_t li, size_t first, size_t after, bool right)
{
    const litryn_line_compose_line l_at = litryn_line_compose_line_at(&b->composed, li);
    const litryn_line_compose_line *l = &l_at;
    for (size_t i = 0; i < l->visual_cluster_count; ++i)
    {
        size_t vi = l->first_visual_cluster + (right ? l->visual_cluster_count - 1 - i : i);
        size_t ci = litryn_line_compose_visual_at(&b->composed, vi);
        ++b->report.work.visual_clusters_examined;
        if (ci >= first && ci < after)
        {
            ++b->report.work.suppressed_clusters_skipped;
            continue;
        }
        if (litryn_line_compose_cluster_at(&b->composed, ci).display_length)
        {
            return ci;
        }
    }
    return SIZE_MAX;
}

static litryn_result scales(builder *b, size_t li, const size_t edges[2], litryn_u64 n[2],
                            litryn_u64 d[2])
{
    const litryn_font_expansion_line line = litryn_font_expansion_line_at(&b->expansion_reader, li);
    const litryn_font_expansion_line *l = &line;
    size_t after = 0;
    n[0] = n[1] = d[0] = d[1] = 1;
    for (size_t i = 0; i < l->adjustment_count; ++i)
    {
        const litryn_font_expansion_adjustment adjustment =
            litryn_font_expansion_adjustment_at(&b->expansion_reader, l->first_adjustment + i);
        const litryn_font_expansion_adjustment *a = &adjustment;
        ++b->report.work.expansion_adjustments_examined;
        if (!a->cluster_count || a->first_cluster < after ||
            a->first_cluster > b->composed.cluster_count ||
            a->cluster_count > b->composed.cluster_count - a->first_cluster ||
            !a->scale_numerator || !a->scale_denominator || a->line != li)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        after = a->first_cluster + a->cluster_count;
        for (size_t side = 0; side < 2; ++side)
        {
            if (edges[side] >= a->first_cluster && edges[side] < after)
            {
                n[side] = a->scale_numerator;
                d[side] = a->scale_denominator;
            }
        }
    }
    return LITRYN_OK;
}

/* Line li's edge cluster ci on `side`, scaled by numerator / denominator, as the policy is asked
 * about it: all but the policy's answer. */
static litryn_result edge_geometry(builder *b, size_t li, size_t ci,
                                   litryn_margin_protrusion_side side, litryn_u64 numerator,
                                   litryn_u64 denominator,
                                   litryn_margin_protrusion_opportunity *out)
{
    const litryn_line_compose_view *v = &b->composed;
    const litryn_line_compose_cluster cv = litryn_line_compose_cluster_at(v, ci);
    const litryn_line_compose_cluster *c = &cv;
    const litryn_line_compose_run *run = litryn_line_compose_run_at(v, c->run).record;
    litryn_fragment_measurement m;
    TRY(litryn_fragment_measure(v, run, ci, 1, 1, &m));
    b->report.work.glyphs_inspected += m.glyphs_inspected;
    const litryn_typesetting_glyph *glyphs = litryn_line_compose_glyphs(v, c->first_glyph);
    litryn_margin_protrusion_opportunity o = {
        .line = li,
        .cluster = ci,
        .display_start = c->display_start,
        .display_length = c->display_length,
        .geometry = {.side = side,
                     .left_glyph = c->glyph_count ? glyphs[0].glyph : UINT32_MAX,
                     .right_glyph = c->glyph_count ? glyphs[c->glyph_count - 1].glyph : UINT32_MAX,
                     .logical_start = c->logical_start,
                     .logical_length = c->logical_length,
                     .affinity = c->affinity,
                     .key = run->key,
                     .face = run->face,
                     .script = run->script,
                     .shaping_direction = run->shaping_direction,
                     .final_direction = run->direction,
                     .final_level = run->level,
                     .units_per_em = run->units_per_em,
                     .design_advance = m.design_advance,
                     .natural_advance = m.advance,
                     .scale_numerator = numerator,
                     .scale_denominator = denominator}};
    litryn_u64 quotient;
    litryn_u64 remainder;
    TRY(litryn_integer_product_ratio((litryn_u64)m.advance, numerator, denominator, &quotient,
                                     &remainder));
    if (quotient > INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    o.geometry.expanded_advance = (int64_t)quotient;
    for (size_t i = 0; i < c->mapping_count; ++i)
    {
        const litryn_line_compose_mapping mv =
            litryn_line_compose_mapping_at(v, c->first_mapping + i);
        const litryn_line_compose_mapping *map = &mv;
        ++b->report.work.mappings_inspected;
        if (map->display_length && map->display_start < c->display_start + c->display_length &&
            map->display_start + map->display_length > c->display_start)
        {
            o.geometry.origin_mask |= UINT32_C(1) << map->origin;
        }
    }
    *out = o;
    return LITRYN_OK;
}

static litryn_result opportunity(builder *b, size_t li, size_t ci,
                                 litryn_margin_protrusion_side side, bool alone,
                                 litryn_u64 numerator, litryn_u64 denominator,
                                 litryn_layout_unit *amount,
                                 litryn_margin_protrusion_source *source, bool *enabled)
{
    const litryn_line_compose_view *v = &b->composed;
    litryn_margin_protrusion_opportunity o;
    TRY(edge_geometry(b, li, ci, side, numerator, denominator, &o));
    const litryn_line_compose_cluster cv = litryn_line_compose_cluster_at(v, ci);
    const litryn_line_compose_cluster *c = &cv;
    litryn_margin_protrusion_limit limit = {0};
    if (b->request->policy)
    {
        litryn_margin_protrusion_policy_request q = {
            .paragraph = litryn_line_compose_line_at(v, o.line).paragraph,
            .line_in_paragraph = b->line_in_paragraph,
            .alone = alone,
            .linebreak = v->linebreak,
            .display_utf8 = litryn_line_compose_text(v, c->display_start),
            .display_length = c->display_length,
            .geometry = o.geometry};
        ++b->report.work.policy_calls;
        TRY(b->request->policy(b->request->policy_user, &q, &limit));
    }
    if (limit.amount < 0 || (!limit.enabled && limit.amount) ||
        limit.amount > o.geometry.expanded_advance ||
        limit.source > LITRYN_MARGIN_PROTRUSION_AMOUNTS)
    {
        b->report.outcome = LITRYN_MARGIN_PROTRUSION_INVALID_POLICY;
        b->report.line = li;
        b->report.opportunity = b->result->count[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES];
        return LITRYN_OK;
    }
    *enabled = limit.enabled;
    *amount = limit.amount;
    *source = limit.source;
    size_t oi = b->result->count[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES]++;
    ++b->result->held;
    ++b->report.work.edge_opportunities;
    b->report.work.enabled_edges += limit.enabled;
    b->report.work.left_edges += side == LITRYN_MARGIN_PROTRUSION_LEFT;
    b->report.work.right_edges += side == LITRYN_MARGIN_PROTRUSION_RIGHT;
    if (limit.enabled && limit.amount)
    {
        litryn_margin_protrusion_adjustment a = {
            .line = li, .opportunity = oi, .cluster = ci, .side = side, .amount = limit.amount};
        TRY(litryn_vector_append(&b->result->adjustments, &a, 1));
        ++b->result->count[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS];
        ++b->report.work.adjustments;
    }
    return LITRYN_OK;
}

static void retain(litryn_margin_protrusion_result *r)
{
    ++r->references;
}

litryn_result litryn_margin_protrusion_opportunity_at(const litryn_margin_protrusion_view *v,
                                                      size_t i,
                                                      litryn_margin_protrusion_opportunity *out)
{
    if (!v || !out || i >= v->opportunity_count || !v->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The line whose opportunities hold it: the last starting at or before it. */
    size_t lo = 0;
    size_t hi = v->line_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_margin_protrusion_line_at(v, mid).first_opportunity <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_margin_protrusion_line l = litryn_margin_protrusion_line_at(v, lo);
    if (i - l.first_opportunity >= l.opportunity_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool right = !l.has_left || i > l.first_opportunity;
    builder b = {0};
    TRY(litryn_tracking_get(v->tracking, &b.tracking));
    TRY(litryn_font_expansion_get(b.tracking.expansion, &b.expansion));
    b.expansion_reader = (litryn_font_expansion_reader){.view = &b.expansion};
    TRY(litryn_justification_get(b.expansion.justification, &b.spacing));
    TRY(litryn_line_compose_get(b.spacing.composition, &b.composed));
    const size_t edges[2] = {l.left_cluster, l.right_cluster};
    if (lo >= b.composed.line_count || edges[right] >= b.composed.cluster_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u64 n[2];
    litryn_u64 d[2];
    TRY(scales(&b, lo, edges, n, d));
    litryn_margin_protrusion_opportunity o;
    TRY(edge_geometry(&b, lo, edges[right],
                      right ? LITRYN_MARGIN_PROTRUSION_RIGHT : LITRYN_MARGIN_PROTRUSION_LEFT,
                      n[right], d[right], &o));
    o.enabled = right ? l.right_enabled : l.left_enabled;
    o.amount = right ? l.right_protrusion : l.left_protrusion;
    o.source = right ? l.right_source : l.left_source;
    *out = o;
    return LITRYN_OK;
}

/* Open a piece at the view's current counts, unless the last one continues into it. */
static litryn_result open_piece(builder *b, const litryn_margin_protrusion_piece *next)
{
    litryn_margin_protrusion_result *r = b->result;
    if (r->pieces.length)
    {
        const litryn_margin_protrusion_piece *last =
            &((const litryn_margin_protrusion_piece *)r->pieces.data)[r->pieces.length - 1];
        bool continues = last->holder == next->holder && last->clusters == next->clusters;
        for (unsigned k = 0; continues && k < LITRYN_MARGIN_PROTRUSION_KINDS; ++k)
        {
            continues = last->move[k] == next->move[k] &&
                        last->at[k] + (r->count[k] - last->start[k]) == next->at[k];
        }
        if (continues)
        {
            return LITRYN_OK;
        }
    }
    litryn_margin_protrusion_piece p = *next;
    for (unsigned k = 0; k < LITRYN_MARGIN_PROTRUSION_KINDS; ++k)
    {
        p.start[k] = r->count[k];
    }
    TRY(litryn_vector_append(&r->pieces, &p, 1));
    if (foreign(r, &p))
    {
        /* Its holder is the previous result or one that result holds a reference to: alive. */
        retain((litryn_margin_protrusion_result *)p.holder);
    }
    return LITRYN_OK;
}

/* Lines from li's records from the previous result, as many as the patch kept with it from one of
 * that result's pieces at the same final advances (none when li's is not): by reference, every
 * number moved by the patch's differences (modular). Their opportunities are read from this
 * composition when read. */
static litryn_result carry(builder *b, size_t li, size_t *carried)
{
    *carried = 0;
    const litryn_line_compose_patch *x = &b->patch;
    size_t from;
    size_t end; /* Past the kept lines li is among. */
    size_t clusters = 0;
    if (li < x->front_lines && x->front_logical)
    {
        from = li;
        end = x->front_lines;
    }
    else if (li >= x->tail_to && x->tail_logical)
    {
        from = x->tail_from + (li - x->tail_to);
        end = b->composed.line_count;
        clusters = x->clusters;
    }
    else
    {
        return LITRYN_OK;
    }
    if (from >= b->was.line_count)
    {
        return LITRYN_OK;
    }
    const litryn_margin_protrusion_piece *q =
        litryn_margin_protrusion_seek(&b->was, LITRYN_MARGIN_PROTRUSION_LINES, from);
    const size_t i = (size_t)(q - b->was.pieces);
    const size_t piece_end = i + 1 < b->was.piece_count
                                 ? b->was.pieces[i + 1].start[LITRYN_MARGIN_PROTRUSION_LINES]
                                 : b->was.line_count;
    const size_t most = end - li < piece_end - from ? end - li : piece_end - from;
    const litryn_margin_protrusion_line *old = q->lines + q->at[LITRYN_MARGIN_PROTRUSION_LINES] +
                                               (from - q->start[LITRYN_MARGIN_PROTRUSION_LINES]);
    size_t n = 0;
    size_t opportunities = 0;
    size_t adjustments = 0;
    while (n < most && old[n].logical_final_advance ==
                           litryn_tracking_line_at(&b->tracking, li + n).final_advance)
    {
        opportunities += old[n].opportunity_count;
        adjustments += old[n].adjustment_count;
        ++n;
    }
    if (!n)
    {
        return LITRYN_OK;
    }
    litryn_margin_protrusion_result *r = b->result;
    litryn_margin_protrusion_piece next = *q;
    next.clusters = q->clusters + clusters;
    /* The old view's numbers of the first line's records become this view's. */
    const size_t was[LITRYN_MARGIN_PROTRUSION_KINDS] = {
        from, old->first_opportunity + q->move[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES],
        old->first_adjustment + q->move[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS]};
    for (unsigned k = 0; k < LITRYN_MARGIN_PROTRUSION_KINDS; ++k)
    {
        next.at[k] = q->at[k] + (was[k] - q->start[k]);
        next.move[k] = q->move[k] + (r->count[k] - was[k]);
    }
    TRY(open_piece(b, &next));
    r->count[LITRYN_MARGIN_PROTRUSION_LINES] += n;
    r->count[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES] += opportunities;
    r->count[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS] += adjustments;
    b->report.work.carried_lines += n;
    *carried = n;
    return LITRYN_OK;
}

static litryn_result build(builder *b)
{
    if (b->composed.line_count != b->spacing.line_count ||
        b->composed.line_count != b->expansion.line_count ||
        b->composed.line_count != b->tracking.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_margin_protrusion_result *r = b->result;
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(&b->composed);
    for (size_t li = 0; li < b->composed.line_count; ++li)
    {
        if (b->previous)
        {
            size_t carried = 0;
            TRY(carry(b, li, &carried));
            if (carried)
            {
                li += carried - 1;
                b->line_in_paragraph = SIZE_MAX;
                continue;
            }
        }
        const size_t paragraph = litryn_line_compose_read_paragraph(&lines, li);
        if (!li || litryn_line_compose_read_paragraph(&lines, li - 1) != paragraph)
        {
            b->line_in_paragraph = 0;
        }
        else if (b->line_in_paragraph != SIZE_MAX)
        {
            ++b->line_in_paragraph;
        }
        else
        {
            /* After carried lines, counted back to its paragraph's first: rare, as a patch keeps
             * whole paragraphs. */
            size_t first = li;
            while (first && litryn_line_compose_read_paragraph(&lines, first - 1) == paragraph)
            {
                --first;
            }
            b->line_in_paragraph = li - first;
        }
        /* Its own records, which it numbers as its view does. */
        const litryn_margin_protrusion_piece own = {
            .holder = r, .at = {r->lines.length, r->held, r->adjustments.length}};
        TRY(open_piece(b, &own));
        litryn_margin_protrusion_line l = {
            .input_line = li,
            .logical_final_advance = litryn_tracking_line_at(&b->tracking, li).final_advance,
            .first_opportunity = r->count[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES],
            .first_adjustment = r->count[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS]};
        if (l.logical_final_advance < 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t first;
        size_t after;
        TRY(suppression(b, li, &first, &after));
        size_t edges[2] = {edge(b, li, first, after, false), edge(b, li, first, after, true)};
        l.left_cluster = edges[0];
        l.right_cluster = edges[1];
        l.has_left = edges[0] != SIZE_MAX;
        l.has_right = edges[1] != SIZE_MAX;
        litryn_u64 n[2];
        litryn_u64 d[2];
        TRY(scales(b, li, edges, n, d));
        for (size_t side = 0; side < 2; ++side)
        {
            if (edges[side] == SIZE_MAX)
            {
                continue;
            }
            TRY(opportunity(b, li, edges[side], (litryn_margin_protrusion_side)side,
                            edges[0] == edges[1], n[side], d[side],
                            side ? &l.right_protrusion : &l.left_protrusion,
                            side ? &l.right_source : &l.left_source,
                            side ? &l.right_enabled : &l.left_enabled));
            if (b->report.outcome != LITRYN_MARGIN_PROTRUSION_READY)
            {
                return LITRYN_OK;
            }
        }
        if (l.left_protrusion > INT64_MAX - l.right_protrusion)
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_layout_unit total = l.left_protrusion + l.right_protrusion;
        if (total > l.logical_final_advance)
        {
            b->report.outcome = LITRYN_MARGIN_PROTRUSION_INVALID_POLICY;
            b->report.line = li;
            return LITRYN_OK;
        }
        l.optical_advance = l.logical_final_advance - total;
        l.opportunity_count =
            r->count[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES] - l.first_opportunity;
        l.adjustment_count = r->count[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS] - l.first_adjustment;
        TRY(litryn_vector_append(&r->lines, &l, 1));
        ++r->count[LITRYN_MARGIN_PROTRUSION_LINES];
        ++b->report.work.lines;
        b->report.work.nonempty_lines += l.has_left;
    }
    return LITRYN_OK;
}

/* Its own pieces read its arrays, which are final once it is built. */
static void seal(litryn_margin_protrusion_result *r)
{
    litryn_margin_protrusion_piece *p = r->pieces.data;
    for (size_t i = 0; i < r->pieces.length; ++i)
    {
        if (!foreign(r, &p[i]))
        {
            p[i].lines = r->lines.data;
            p[i].adjustments = r->adjustments.data;
        }
    }
}

/* More than this many pieces: the records are copied into the result, which then holds them all. */
#define PIECE_LIMIT 64

static litryn_result flatten(builder *b)
{
    litryn_margin_protrusion_result *r = b->result;
    litryn_margin_protrusion_view v;
    TRY(litryn_margin_protrusion_get(r, &v));
    litryn_vector lines = {0};
    litryn_vector adjustments = {0};
    litryn_result s =
        litryn_vector_init(&lines, r->allocator, sizeof(litryn_margin_protrusion_line),
                           _Alignof(litryn_margin_protrusion_line));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&adjustments, r->allocator,
                               sizeof(litryn_margin_protrusion_adjustment),
                               _Alignof(litryn_margin_protrusion_adjustment));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve_exact(&lines, v.line_count);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve_exact(&adjustments, v.adjustment_count);
    }
    for (size_t i = 0; s == LITRYN_OK && i < v.line_count; ++i)
    {
        const litryn_margin_protrusion_line l = litryn_margin_protrusion_line_at(&v, i);
        s = litryn_vector_append(&lines, &l, 1);
    }
    for (size_t i = 0; s == LITRYN_OK && i < v.adjustment_count; ++i)
    {
        const litryn_margin_protrusion_adjustment a = litryn_margin_protrusion_adjustment_at(&v, i);
        s = litryn_vector_append(&adjustments, &a, 1);
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&adjustments);
        litryn_vector_destroy(&lines);
        return s;
    }
    const litryn_margin_protrusion_piece *p = r->pieces.data;
    for (size_t i = 0; i < r->pieces.length; ++i)
    {
        if (foreign(r, &p[i]))
        {
            litryn_margin_protrusion_destroy((litryn_margin_protrusion_result *)p[i].holder);
        }
    }
    litryn_vector_destroy(&r->lines);
    litryn_vector_destroy(&r->adjustments);
    r->lines = lines;
    r->adjustments = adjustments;
    r->held = v.opportunity_count;
    r->pieces.length = 0;
    const litryn_margin_protrusion_piece all = {
        .lines = lines.data, .adjustments = adjustments.data, .holder = r};
    return litryn_vector_append(&r->pieces, &all, 1);
}

litryn_result litryn_margin_protrusion_build(litryn_allocator allocator,
                                             const litryn_margin_protrusion_request *request,
                                             litryn_margin_protrusion_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->tracking || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.request = request, .report = {.line = SIZE_MAX, .opportunity = SIZE_MAX}};
    TRY(litryn_tracking_get(request->tracking, &b.tracking));
    TRY(litryn_font_expansion_get(b.tracking.expansion, &b.expansion));
    b.expansion_reader = (litryn_font_expansion_reader){.view = &b.expansion};
    TRY(litryn_justification_get(b.expansion.justification, &b.spacing));
    b.spacing_reader = (litryn_justification_reader){.view = &b.spacing};
    TRY(litryn_line_compose_get(b.spacing.composition, &b.composed));
    TRY(litryn_line_compose_patch_get(b.spacing.composition, &b.patch));
    b.previous =
        request->previous && b.patch.from && request->previous->origin == b.patch.from_origin
            ? request->previous
            : NULL;
    if (b.previous)
    {
        TRY(litryn_margin_protrusion_get(b.previous, &b.was));
    }
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_margin_protrusion_result),
                        (void **)&b.result));
    *b.result = (litryn_margin_protrusion_result){.allocator = allocator,
                                                  .tracking = request->tracking,
                                                  .references = 1,
                                                  .origin = b.patch.origin};
    litryn_result status =
        litryn_vector_init(&b.result->pieces, allocator, sizeof(litryn_margin_protrusion_piece),
                           _Alignof(litryn_margin_protrusion_piece));
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.result->lines, allocator, sizeof(litryn_margin_protrusion_line),
                               _Alignof(litryn_margin_protrusion_line));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->adjustments, allocator,
                                    sizeof(litryn_margin_protrusion_adjustment),
                                    _Alignof(litryn_margin_protrusion_adjustment));
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    if (status == LITRYN_OK)
    {
        seal(b.result);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_MARGIN_PROTRUSION_READY &&
        b.result->pieces.length > PIECE_LIMIT)
    {
        status = flatten(&b);
    }
    if (status != LITRYN_OK || b.report.outcome != LITRYN_MARGIN_PROTRUSION_READY)
    {
        litryn_margin_protrusion_destroy(b.result);
    }
    else
    {
        b.report.result = b.result;
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    return status;
}

void litryn_margin_protrusion_destroy(litryn_margin_protrusion_result *r)
{
    if (!r || --r->references)
    {
        return;
    }
    const litryn_margin_protrusion_piece *p = r->pieces.data;
    for (size_t i = 0; i < r->pieces.length; ++i)
    {
        if (foreign(r, &p[i]))
        {
            litryn_margin_protrusion_destroy((litryn_margin_protrusion_result *)p[i].holder);
        }
    }
    litryn_vector_destroy(&r->pieces);
    litryn_vector_destroy(&r->adjustments);
    litryn_vector_destroy(&r->lines);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_margin_protrusion_result));
}

litryn_result litryn_margin_protrusion_get(const litryn_margin_protrusion_result *r,
                                           litryn_margin_protrusion_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_margin_protrusion_piece *p = r->pieces.data;
    /* One piece of its own records, numbered as they are: they are the view's arrays. */
    const bool flat = r->pieces.length == 0 ||
                      (r->pieces.length == 1 && !foreign(r, p) && !p->at[0] && !p->at[1] &&
                       !p->at[2] && !p->move[0] && !p->move[1] && !p->move[2]);
    *out = (litryn_margin_protrusion_view){
        .result = r,
        .tracking = r->tracking,
        .line_count = r->count[LITRYN_MARGIN_PROTRUSION_LINES],
        .opportunity_count = r->count[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES],
        .adjustment_count = r->count[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS],
        .pieces = p,
        .piece_count = r->pieces.length,
        .lines = flat ? r->lines.data : NULL,
        .adjustments = flat ? r->adjustments.data : NULL};
    return LITRYN_OK;
}

static bool same_script(litryn_typesetting_script a, litryn_typesetting_script c)
{
    return a.tag[0] == c.tag[0] && a.tag[1] == c.tag[1] && a.tag[2] == c.tag[2] &&
           a.tag[3] == c.tag[3];
}

static bool same_rational(litryn_quantity_rational a, litryn_quantity_rational c)
{
    return a.numerator == c.numerator && a.denominator == c.denominator && a.negative == c.negative;
}

static bool same_key(const litryn_typesetting_key *a, const litryn_typesetting_key *c)
{
    return a->family.offset == c->family.offset && a->family.length == c->family.length &&
           a->language.offset == c->language.offset && a->language.length == c->language.length &&
           same_rational(a->size.absolute, c->size.absolute) &&
           same_rational(a->size.em, c->size.em) && a->weight == c->weight &&
           a->width == c->width && a->style == c->style && litryn_typesetting_same_features(a, c) &&
           litryn_typesetting_same_tracking(a, c) && litryn_typesetting_same_position(a, c) &&
           litryn_typesetting_same_transform(a, c);
}

static bool same_opportunity(const litryn_margin_protrusion_opportunity *x,
                             const litryn_margin_protrusion_opportunity *y)
{
    const litryn_margin_protrusion_geometry *g = &x->geometry;
    const litryn_margin_protrusion_geometry *h = &y->geometry;
    return x->line == y->line && x->cluster == y->cluster && x->display_start == y->display_start &&
           x->display_length == y->display_length && x->enabled == y->enabled &&
           x->amount == y->amount && x->source == y->source && g->side == h->side &&
           g->left_glyph == h->left_glyph && g->right_glyph == h->right_glyph &&
           g->logical_start == h->logical_start && g->logical_length == h->logical_length &&
           g->affinity == h->affinity && same_key(&g->key, &h->key) &&
           g->face.value == h->face.value && same_script(g->script, h->script) &&
           g->shaping_direction == h->shaping_direction &&
           g->final_direction == h->final_direction && g->final_level == h->final_level &&
           g->units_per_em == h->units_per_em && g->design_advance == h->design_advance &&
           g->natural_advance == h->natural_advance && g->scale_numerator == h->scale_numerator &&
           g->scale_denominator == h->scale_denominator &&
           g->expanded_advance == h->expanded_advance && g->origin_mask == h->origin_mask;
}

bool litryn_margin_protrusion_equal(const litryn_margin_protrusion_result *x,
                                    const litryn_margin_protrusion_result *y)
{
    litryn_margin_protrusion_view xv;
    litryn_margin_protrusion_view yv;
    if (!x || !y || litryn_margin_protrusion_get(x, &xv) != LITRYN_OK ||
        litryn_margin_protrusion_get(y, &yv) != LITRYN_OK || xv.line_count != yv.line_count ||
        xv.opportunity_count != yv.opportunity_count || xv.adjustment_count != yv.adjustment_count)
    {
        return false;
    }
    for (size_t i = 0; i < xv.line_count; ++i)
    {
        const litryn_margin_protrusion_line a = litryn_margin_protrusion_line_at(&xv, i);
        const litryn_margin_protrusion_line c = litryn_margin_protrusion_line_at(&yv, i);
        if (a.input_line != c.input_line || a.logical_final_advance != c.logical_final_advance ||
            a.left_protrusion != c.left_protrusion || a.right_protrusion != c.right_protrusion ||
            a.optical_advance != c.optical_advance || a.has_left != c.has_left ||
            a.has_right != c.has_right || a.left_enabled != c.left_enabled ||
            a.right_enabled != c.right_enabled || a.left_source != c.left_source ||
            a.right_source != c.right_source || a.left_cluster != c.left_cluster ||
            a.right_cluster != c.right_cluster || a.first_opportunity != c.first_opportunity ||
            a.opportunity_count != c.opportunity_count ||
            a.first_adjustment != c.first_adjustment || a.adjustment_count != c.adjustment_count)
        {
            return false;
        }
    }
    for (size_t i = 0; i < xv.opportunity_count; ++i)
    {
        litryn_margin_protrusion_opportunity a;
        litryn_margin_protrusion_opportunity c;
        if (litryn_margin_protrusion_opportunity_at(&xv, i, &a) != LITRYN_OK ||
            litryn_margin_protrusion_opportunity_at(&yv, i, &c) != LITRYN_OK ||
            !same_opportunity(&a, &c))
        {
            return false;
        }
    }
    for (size_t i = 0; i < xv.adjustment_count; ++i)
    {
        const litryn_margin_protrusion_adjustment a =
            litryn_margin_protrusion_adjustment_at(&xv, i);
        const litryn_margin_protrusion_adjustment c =
            litryn_margin_protrusion_adjustment_at(&yv, i);
        if (a.line != c.line || a.opportunity != c.opportunity || a.cluster != c.cluster ||
            a.side != c.side || a.amount != c.amount)
        {
            return false;
        }
    }
    return true;
}
