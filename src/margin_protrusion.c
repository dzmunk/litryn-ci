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
    litryn_vector lines, opportunities, adjustments;
    litryn_u64 stamp; /* Its composition's (litryn_line_compose_patch), zero for none. */
};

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
    const litryn_margin_protrusion_result *previous; /* When the patch is from its composition. */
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
    const litryn_line_compose_line *l = &b->composed.lines[li];
    for (size_t i = 0; i < l->visual_cluster_count; ++i)
    {
        size_t vi = l->first_visual_cluster + (right ? l->visual_cluster_count - 1 - i : i);
        size_t ci = b->composed.visual_clusters[vi].cluster;
        ++b->report.work.visual_clusters_examined;
        if (ci >= first && ci < after)
        {
            ++b->report.work.suppressed_clusters_skipped;
            continue;
        }
        if (b->composed.clusters[ci].display_length)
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

static litryn_result opportunity(builder *b, size_t li, size_t ci,
                                 litryn_margin_protrusion_side side, litryn_u64 numerator,
                                 litryn_u64 denominator, litryn_layout_unit *amount)
{
    const litryn_line_compose_view *v = &b->composed;
    const litryn_line_compose_cluster *c = &v->clusters[ci];
    const litryn_line_compose_run *run = &v->runs[c->run];
    litryn_fragment_measurement m;
    TRY(litryn_fragment_measure(v, run, ci, 1, 1, &m));
    b->report.work.glyphs_inspected += m.glyphs_inspected;
    litryn_margin_protrusion_opportunity o = {
        .line = li,
        .cluster = ci,
        .display_start = c->display_start,
        .display_length = c->display_length,
        .geometry = {.side = side,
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
        const litryn_line_compose_mapping *map = &v->mappings[c->first_mapping + i];
        ++b->report.work.mappings_inspected;
        if (map->display_length && map->display_start < c->display_start + c->display_length &&
            map->display_start + map->display_length > c->display_start)
        {
            o.geometry.origin_mask |= UINT32_C(1) << map->origin;
        }
    }
    litryn_margin_protrusion_limit limit = {0};
    if (b->request->policy)
    {
        litryn_margin_protrusion_policy_request q = {.paragraph = v->lines[o.line].paragraph,
                                                     .linebreak = v->linebreak,
                                                     .display_utf8 =
                                                         v->display_utf8 + c->display_start,
                                                     .display_length = c->display_length,
                                                     .geometry = o.geometry};
        ++b->report.work.policy_calls;
        TRY(b->request->policy(b->request->policy_user, &q, &limit));
    }
    if (limit.amount < 0 || (!limit.enabled && limit.amount) ||
        limit.amount > o.geometry.expanded_advance)
    {
        b->report.outcome = LITRYN_MARGIN_PROTRUSION_INVALID_POLICY;
        b->report.line = li;
        b->report.opportunity = b->result->opportunities.length;
        return LITRYN_OK;
    }
    o.enabled = limit.enabled;
    o.amount = *amount = limit.amount;
    size_t oi = b->result->opportunities.length;
    TRY(litryn_vector_append(&b->result->opportunities, &o, 1));
    ++b->report.work.edge_opportunities;
    b->report.work.enabled_edges += limit.enabled;
    b->report.work.left_edges += side == LITRYN_MARGIN_PROTRUSION_LEFT;
    b->report.work.right_edges += side == LITRYN_MARGIN_PROTRUSION_RIGHT;
    if (limit.enabled && limit.amount)
    {
        litryn_margin_protrusion_adjustment a = {
            .line = li, .opportunity = oi, .cluster = ci, .side = side, .amount = limit.amount};
        TRY(litryn_vector_append(&b->result->adjustments, &a, 1));
        ++b->report.work.adjustments;
    }
    return LITRYN_OK;
}

/* Line li's records from the previous result, when the patch kept it there at the same final
 * advance: every index moved by the patch's differences (modular), its opportunities' keys read
 * from this composition's runs (a key's strings are ranges of this evaluation's pool). */
static litryn_result carry(builder *b, size_t li, bool *carried)
{
    *carried = false;
    const litryn_margin_protrusion_result *was = b->previous;
    const litryn_line_compose_patch *x = &b->patch;
    size_t from;
    size_t clusters = 0;
    size_t bytes = 0;
    size_t logical = 0;
    if (li < x->front_lines && x->front_logical)
    {
        from = li;
    }
    else if (li >= x->tail_to && x->tail_logical)
    {
        from = x->tail_from + (li - x->tail_to);
        clusters = x->clusters;
        bytes = x->bytes;
        logical = x->logical;
    }
    else
    {
        return LITRYN_OK;
    }
    if (from >= was->lines.length)
    {
        return LITRYN_OK;
    }
    const litryn_margin_protrusion_line *old =
        &((const litryn_margin_protrusion_line *)was->lines.data)[from];
    if (old->logical_final_advance != b->tracking.lines[li].final_advance)
    {
        return LITRYN_OK;
    }
    litryn_margin_protrusion_result *r = b->result;
    litryn_margin_protrusion_line l = *old;
    l.input_line = li;
    l.left_cluster = l.has_left ? l.left_cluster + clusters : SIZE_MAX;
    l.right_cluster = l.has_right ? l.right_cluster + clusters : SIZE_MAX;
    l.first_opportunity = r->opportunities.length;
    l.first_adjustment = r->adjustments.length;
    const litryn_margin_protrusion_opportunity *os = was->opportunities.data;
    for (size_t i = 0; i < old->opportunity_count; ++i)
    {
        litryn_margin_protrusion_opportunity o = os[old->first_opportunity + i];
        o.line = li;
        o.cluster += clusters;
        o.display_start += bytes;
        o.geometry.logical_start += logical;
        if (o.cluster >= b->composed.cluster_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        o.geometry.key = b->composed.runs[b->composed.clusters[o.cluster].run].key;
        TRY(litryn_vector_append(&r->opportunities, &o, 1));
    }
    const litryn_margin_protrusion_adjustment *as = was->adjustments.data;
    for (size_t i = 0; i < old->adjustment_count; ++i)
    {
        litryn_margin_protrusion_adjustment a = as[old->first_adjustment + i];
        a.line = li;
        a.opportunity = a.opportunity - old->first_opportunity + l.first_opportunity;
        a.cluster += clusters;
        TRY(litryn_vector_append(&r->adjustments, &a, 1));
    }
    TRY(litryn_vector_append(&r->lines, &l, 1));
    ++b->report.work.carried_lines;
    *carried = true;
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
    for (size_t li = 0; li < b->composed.line_count; ++li)
    {
        if (b->previous)
        {
            bool carried = false;
            TRY(carry(b, li, &carried));
            if (carried)
            {
                continue;
            }
        }
        litryn_margin_protrusion_line l = {.input_line = li,
                                           .logical_final_advance =
                                               b->tracking.lines[li].final_advance,
                                           .first_opportunity = b->result->opportunities.length,
                                           .first_adjustment = b->result->adjustments.length};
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
            TRY(opportunity(b, li, edges[side], (litryn_margin_protrusion_side)side, n[side],
                            d[side], side ? &l.right_protrusion : &l.left_protrusion));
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
        l.opportunity_count = b->result->opportunities.length - l.first_opportunity;
        l.adjustment_count = b->result->adjustments.length - l.first_adjustment;
        TRY(litryn_vector_append(&b->result->lines, &l, 1));
        ++b->report.work.lines;
        b->report.work.nonempty_lines += l.has_left;
    }
    return LITRYN_OK;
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
    b.previous = request->previous && b.patch.from && request->previous->stamp == b.patch.from
                     ? request->previous
                     : NULL;
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_margin_protrusion_result),
                        (void **)&b.result));
    *b.result = (litryn_margin_protrusion_result){
        .allocator = allocator, .tracking = request->tracking, .stamp = b.patch.stamp};
    litryn_result status =
        litryn_vector_init(&b.result->lines, allocator, sizeof(litryn_margin_protrusion_line),
                           _Alignof(litryn_margin_protrusion_line));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->opportunities, allocator,
                                    sizeof(litryn_margin_protrusion_opportunity),
                                    _Alignof(litryn_margin_protrusion_opportunity));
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
    if (!r)
    {
        return;
    }
    litryn_vector_destroy(&r->adjustments);
    litryn_vector_destroy(&r->opportunities);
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
    *out = (litryn_margin_protrusion_view){.tracking = r->tracking,
                                           .lines = r->lines.data,
                                           .line_count = r->lines.length,
                                           .opportunities = r->opportunities.data,
                                           .opportunity_count = r->opportunities.length,
                                           .adjustments = r->adjustments.data,
                                           .adjustment_count = r->adjustments.length};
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
           a->style == c->style && a->features_on == c->features_on &&
           a->features_off == c->features_off && litryn_typesetting_same_tracking(a, c) &&
           litryn_typesetting_same_position(a, c);
}

static bool same_opportunity(const litryn_margin_protrusion_opportunity *x,
                             const litryn_margin_protrusion_opportunity *y)
{
    const litryn_margin_protrusion_geometry *g = &x->geometry;
    const litryn_margin_protrusion_geometry *h = &y->geometry;
    return x->line == y->line && x->cluster == y->cluster && x->display_start == y->display_start &&
           x->display_length == y->display_length && x->enabled == y->enabled &&
           x->amount == y->amount && g->side == h->side && g->logical_start == h->logical_start &&
           g->logical_length == h->logical_length && g->affinity == h->affinity &&
           same_key(&g->key, &h->key) && g->face.value == h->face.value &&
           same_script(g->script, h->script) && g->shaping_direction == h->shaping_direction &&
           g->final_direction == h->final_direction && g->final_level == h->final_level &&
           g->units_per_em == h->units_per_em && g->design_advance == h->design_advance &&
           g->natural_advance == h->natural_advance && g->scale_numerator == h->scale_numerator &&
           g->scale_denominator == h->scale_denominator &&
           g->expanded_advance == h->expanded_advance && g->origin_mask == h->origin_mask;
}

bool litryn_margin_protrusion_equal(const litryn_margin_protrusion_result *x,
                                    const litryn_margin_protrusion_result *y)
{
    if (!x || !y || x->lines.length != y->lines.length ||
        x->opportunities.length != y->opportunities.length ||
        x->adjustments.length != y->adjustments.length)
    {
        return false;
    }
    const litryn_margin_protrusion_line *xl = x->lines.data;
    const litryn_margin_protrusion_line *yl = y->lines.data;
    for (size_t i = 0; i < x->lines.length; ++i)
    {
        const litryn_margin_protrusion_line *a = &xl[i];
        const litryn_margin_protrusion_line *c = &yl[i];
        if (a->input_line != c->input_line ||
            a->logical_final_advance != c->logical_final_advance ||
            a->left_protrusion != c->left_protrusion ||
            a->right_protrusion != c->right_protrusion ||
            a->optical_advance != c->optical_advance || a->has_left != c->has_left ||
            a->has_right != c->has_right || a->left_cluster != c->left_cluster ||
            a->right_cluster != c->right_cluster || a->first_opportunity != c->first_opportunity ||
            a->opportunity_count != c->opportunity_count ||
            a->first_adjustment != c->first_adjustment ||
            a->adjustment_count != c->adjustment_count)
        {
            return false;
        }
    }
    const litryn_margin_protrusion_opportunity *xo = x->opportunities.data;
    const litryn_margin_protrusion_opportunity *yo = y->opportunities.data;
    for (size_t i = 0; i < x->opportunities.length; ++i)
    {
        if (!same_opportunity(&xo[i], &yo[i]))
        {
            return false;
        }
    }
    const litryn_margin_protrusion_adjustment *xa = x->adjustments.data;
    const litryn_margin_protrusion_adjustment *ya = y->adjustments.data;
    for (size_t i = 0; i < x->adjustments.length; ++i)
    {
        if (xa[i].line != ya[i].line || xa[i].opportunity != ya[i].opportunity ||
            xa[i].cluster != ya[i].cluster || xa[i].side != ya[i].side ||
            xa[i].amount != ya[i].amount)
        {
            return false;
        }
    }
    return true;
}
