#include "fragment_measure.h"
#include "integer_ratio.h"
#include "tracking_internal.h"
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

struct litryn_tracking_result
{
    litryn_allocator allocator;
    const litryn_font_expansion_result *expansion;
    litryn_vector lines, opportunities, adjustments;
};

typedef struct scale
{
    litryn_u64 numerator, denominator;
} scale;

typedef struct builder
{
    const litryn_tracking_request *request;
    litryn_tracking_result *result;
    litryn_tracking_report report;
    const bool *enabled;
    size_t enabled_count;
    litryn_font_expansion_view expansion;
    litryn_font_expansion_reader expansion_reader;
    litryn_justification_view spacing;
    litryn_justification_reader spacing_reader;
    litryn_line_compose_view composed;
    litryn_vector scales; /* Reused per-line logical-cluster index, never published. */
    size_t first_cluster;
} builder;

static litryn_result add(int64_t a, int64_t b, int64_t *out)
{
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

static litryn_result index_line(builder *b, size_t li, size_t *suppressed_first,
                                size_t *suppressed_end)
{
    const litryn_line_compose_line *l = &b->composed.lines[li];
    if (b->enabled && l->paragraph >= b->enabled_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *suppressed_first = SIZE_MAX;
    *suppressed_end = 0;
    const litryn_justification_line line = litryn_justification_line_at(&b->spacing_reader, li);
    const litryn_justification_line *j = &line;
    for (size_t i = 0; i < j->adjustment_count; ++i)
    {
        const litryn_spacing_adjustment adjustment =
            litryn_justification_adjustment_at(&b->spacing_reader, j->first_adjustment + i);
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
        if (*suppressed_first == SIZE_MAX)
        {
            *suppressed_first = a->cluster;
            *suppressed_end = end;
        }
        else if (end == *suppressed_first)
        {
            *suppressed_first = a->cluster;
        }
        else if (a->cluster == *suppressed_end)
        {
            *suppressed_end = end;
        }
        else
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    b->scales.length = 0;
    b->first_cluster =
        l->run_count ? litryn_line_compose_run_at(&b->composed, l->first_run).first_cluster : 0;
    size_t count = 0;
    for (size_t ri = 0; ri < l->run_count; ++ri)
    {
        const litryn_line_compose_run_ref r =
            litryn_line_compose_run_at(&b->composed, l->first_run + ri);
        if (count > SIZE_MAX - b->first_cluster || r.record->cluster_count > SIZE_MAX - count ||
            r.first_cluster != b->first_cluster + count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        count += r.record->cluster_count;
    }
    if (b->first_cluster > b->composed.cluster_count ||
        count > b->composed.cluster_count - b->first_cluster)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i)
    {
        scale s = {.numerator = 1, .denominator = 1};
        TRY(litryn_vector_append(&b->scales, &s, 1));
    }
    b->report.work.scale_clusters_indexed += count;
    const litryn_font_expansion_line e_line =
        litryn_font_expansion_line_at(&b->expansion_reader, li);
    const litryn_font_expansion_line *e = &e_line;
    size_t after = b->first_cluster;
    for (size_t i = 0; i < e->adjustment_count; ++i)
    {
        const litryn_font_expansion_adjustment adjustment =
            litryn_font_expansion_adjustment_at(&b->expansion_reader, e->first_adjustment + i);
        const litryn_font_expansion_adjustment *a = &adjustment;
        ++b->report.work.expansion_adjustments_examined;
        if (!a->cluster_count || a->first_cluster < after ||
            a->first_cluster - b->first_cluster > count ||
            a->cluster_count > count - (a->first_cluster - b->first_cluster) ||
            !a->scale_numerator || !a->scale_denominator || a->line != li)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        after = a->first_cluster + a->cluster_count;
        scale *scales = b->scales.data;
        for (size_t ci = a->first_cluster; ci < after; ++ci)
        {
            scales[ci - b->first_cluster] =
                (scale){.numerator = a->scale_numerator, .denominator = a->scale_denominator};
        }
    }
    return LITRYN_OK;
}

static litryn_result describe(builder *b, size_t ci, litryn_tracking_cluster *out)
{
    if (ci < b->first_cluster || ci - b->first_cluster >= b->scales.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_compose_view *v = &b->composed;
    const litryn_line_compose_cluster cv = litryn_line_compose_cluster_at(v, ci);
    const litryn_line_compose_cluster *c = &cv;
    const litryn_line_compose_run *r = litryn_line_compose_run_at(v, c->run).record;
    const scale *s = &((const scale *)b->scales.data)[ci - b->first_cluster];
    litryn_fragment_measurement m;
    TRY(litryn_fragment_measure(v, r, ci, 1, 1, &m));
    b->report.work.glyphs_inspected += m.glyphs_inspected;
    litryn_tracking_cluster d = {.display_utf8 = litryn_line_compose_text(v, c->display_start),
                                 .display_length = c->display_length,
                                 .logical_start = c->logical_start,
                                 .logical_length = c->logical_length,
                                 .affinity = c->affinity,
                                 .key = r->key,
                                 .face = r->face,
                                 .script = r->script,
                                 .shaping_direction = r->shaping_direction,
                                 .final_direction = r->direction,
                                 .final_level = r->level,
                                 .units_per_em = r->units_per_em,
                                 .design_advance = m.design_advance,
                                 .natural_advance = m.advance,
                                 .scale_numerator = s->numerator,
                                 .scale_denominator = s->denominator};
    litryn_u64 quotient;
    litryn_u64 remainder;
    TRY(litryn_integer_product_ratio((litryn_u64)m.advance, s->numerator, s->denominator, &quotient,
                                     &remainder));
    if (quotient > INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    d.expanded_advance = (int64_t)quotient;
    for (size_t i = 0; i < c->mapping_count; ++i)
    {
        const litryn_line_compose_mapping mv =
            litryn_line_compose_mapping_at(v, c->first_mapping + i);
        const litryn_line_compose_mapping *map = &mv;
        ++b->report.work.mappings_inspected;
        if (map->display_length && map->display_start < c->display_start + c->display_length &&
            map->display_start + map->display_length > c->display_start)
        {
            d.origin_mask |= UINT32_C(1) << map->origin;
        }
    }
    *out = d;
    return LITRYN_OK;
}

static litryn_result discover(builder *b, litryn_tracking_line *line)
{
    size_t li = line->input_line;
    size_t first;
    size_t end;
    TRY(index_line(b, li, &first, &end));
    const litryn_line_compose_line *l = &b->composed.lines[li];
    if (b->enabled && l->paragraph >= b->enabled_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t previous = SIZE_MAX;
    litryn_tracking_cluster left = {0};
    for (size_t vi = 0; vi < l->visual_cluster_count; ++vi)
    {
        size_t ci = litryn_line_compose_visual_at(&b->composed, l->first_visual_cluster + vi);
        ++b->report.work.visual_clusters_examined;
        if (ci >= b->composed.cluster_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        bool suppressed = ci >= first && ci < end;
        if (suppressed || !litryn_line_compose_cluster_at(&b->composed, ci).display_length)
        {
            b->report.work.suppressed_clusters_skipped += suppressed;
            previous = SIZE_MAX;
            continue;
        }
        litryn_tracking_cluster right;
        TRY(describe(b, ci, &right));
        if (previous != SIZE_MAX)
        {
            litryn_tracking_capacity capacity = {0};
            if (b->request->policy && (!b->enabled || b->enabled[l->paragraph]))
            {
                litryn_tracking_policy_request q = {.paragraph = b->composed.lines[li].paragraph,
                                                    .linebreak = b->composed.linebreak,
                                                    .left = left,
                                                    .right = right};
                ++b->report.work.policy_calls;
                TRY(b->request->policy(b->request->policy_user, &q, &capacity));
            }
            if (!litryn_tracking_capacity_valid(capacity))
            {
                b->report.outcome = LITRYN_TRACKING_INVALID_POLICY;
                b->report.line = li;
                b->report.opportunity = b->result->opportunities.length;
                return LITRYN_OK;
            }
            litryn_tracking_opportunity o = {.line = li,
                                             .left_cluster = previous,
                                             .right_cluster = ci,
                                             .left = left,
                                             .right = right,
                                             .adjustable = capacity.adjustable,
                                             .stretch = capacity.stretch,
                                             .shrink = capacity.shrink};
            TRY(add(line->total_stretch, o.stretch, &line->total_stretch));
            TRY(add(line->total_shrink, o.shrink, &line->total_shrink));
            TRY(litryn_vector_append(&b->result->opportunities, &o, 1));
            ++b->report.work.opportunities;
            b->report.work.adjustable_opportunities += o.adjustable;
        }
        previous = ci;
        left = right;
    }
    return LITRYN_OK;
}

static litryn_result distribute(builder *b, litryn_tracking_line *line)
{
    bool shrink = line->requested_residual < 0;
    litryn_u64 wanted = (litryn_u64)(shrink ? -line->requested_residual : line->requested_residual);
    litryn_u64 capacity = (litryn_u64)(shrink ? line->total_shrink : line->total_stretch);
    litryn_u64 amount = wanted < capacity ? wanted : capacity;
    if (!amount)
    {
        return LITRYN_OK;
    }
    b->report.work.shrink_lines += shrink;
    b->report.work.stretch_lines += !shrink;
    litryn_u64 cumulative = 0;
    litryn_u64 previous = 0;
    const litryn_tracking_opportunity *ops = b->result->opportunities.data;
    for (size_t i = line->first_opportunity; i < b->result->opportunities.length; ++i)
    {
        const litryn_tracking_opportunity *o = &ops[i];
        litryn_u64 c = (litryn_u64)(shrink ? o->shrink : o->stretch);
        cumulative += c; /* Bounded by the checked nonnegative total. */
        litryn_u64 q;
        litryn_u64 r;
        TRY(litryn_integer_product_ratio(amount, cumulative, capacity, &q, &r));
        litryn_u64 part = q - previous;
        previous = q;
        if (part > c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!part)
        {
            continue;
        }
        int64_t delta = shrink ? -(int64_t)part : (int64_t)part;
        litryn_tracking_adjustment a = {.line = line->input_line,
                                        .opportunity = i,
                                        .left_cluster = o->left_cluster,
                                        .right_cluster = o->right_cluster,
                                        .advance_delta = delta};
        TRY(litryn_vector_append(&b->result->adjustments, &a, 1));
        TRY(add(line->applied_tracking, delta, &line->applied_tracking));
        ++b->report.work.adjustments;
        ++b->report.work.tracked_boundaries;
    }
    if (cumulative != capacity || previous != amount)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static litryn_result build(builder *b)
{
    if (b->expansion.line_count != b->spacing.line_count ||
        b->expansion.line_count != b->composed.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t li = 0; li < b->expansion.line_count; ++li)
    {
        const litryn_font_expansion_line e_line =
            litryn_font_expansion_line_at(&b->expansion_reader, li);
        const litryn_font_expansion_line *e = &e_line;
        litryn_tracking_line l = {.input_line = li,
                                  .expansion_final_advance = e->final_advance,
                                  .requested_residual = e->residual,
                                  .first_opportunity = b->result->opportunities.length,
                                  .first_adjustment = b->result->adjustments.length};
        const litryn_justification_line spaced =
            litryn_justification_line_at(&b->spacing_reader, li);
        litryn_layout_unit target = spaced.target_advance;
        if (target <= 0 || e->final_advance < 0 || e->residual == INT64_MIN)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A justified last or forced line (`full-justify`) is spaced as a soft line is. */
        bool eligible =
            (b->composed.lines[li].end == LITRYN_LINEFLOW_SOFT_WRAP || spaced.justified) &&
            b->composed.lines[li].display_length;
        if (eligible)
        {
            if (e->residual != target - e->final_advance)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            ++b->report.work.eligible_lines;
            /* Without a policy every capacity is zero: no pair can move, so none is published. */
            if (b->request->policy)
            {
                TRY(discover(b, &l));
                if (b->report.outcome != LITRYN_TRACKING_READY)
                {
                    return LITRYN_OK;
                }
                TRY(distribute(b, &l));
            }
        }
        TRY(add(l.expansion_final_advance, l.applied_tracking, &l.final_advance));
        if (l.final_advance < 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        l.residual = eligible ? target - l.final_advance : 0;
        l.tracked = l.applied_tracking != 0;
        l.underfull = eligible && l.residual > 0;
        l.overfull = l.final_advance > target;
        l.opportunity_count = b->result->opportunities.length - l.first_opportunity;
        l.adjustment_count = b->result->adjustments.length - l.first_adjustment;
        if (l.opportunity_count > b->report.work.peak_opportunities)
        {
            b->report.work.peak_opportunities = l.opportunity_count;
        }
        TRY(litryn_vector_append(&b->result->lines, &l, 1));
        ++b->report.work.lines;
    }
    return LITRYN_OK;
}

litryn_result litryn_tracking_build(litryn_allocator allocator,
                                    const litryn_tracking_request *request,
                                    litryn_tracking_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->expansion || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_justification_view jv;
    litryn_line_compose_view cv;
    litryn_font_expansion_view ev;
    TRY(litryn_font_expansion_get(request->expansion, &ev));
    TRY(litryn_justification_get(ev.justification, &jv));
    TRY(litryn_line_compose_get(jv.composition, &cv));
    return litryn_tracking_build_view(allocator, request, &cv, &jv, &ev, out);
}

bool litryn_tracking_capacity_valid(litryn_tracking_capacity c)
{
    return c.stretch >= 0 && c.shrink >= 0 && (c.adjustable || (!c.stretch && !c.shrink));
}

static litryn_result build_masked(litryn_allocator allocator,
                                  const litryn_tracking_request *request,
                                  const litryn_line_compose_view *cv,
                                  const litryn_justification_view *jv,
                                  const litryn_font_expansion_view *ev, litryn_tracking_report *out,
                                  const bool *enabled, size_t enabled_count)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !cv || !jv || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.request = request,
                 .composed = *cv,
                 .spacing = *jv,
                 .report = {.line = SIZE_MAX, .opportunity = SIZE_MAX}};
    if (!ev)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b.expansion = *ev;
    b.expansion_reader = (litryn_font_expansion_reader){.view = &b.expansion};
    b.spacing_reader = (litryn_justification_reader){.view = &b.spacing};
    if (enabled && enabled_count != b.composed.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b.enabled = enabled;
    b.enabled_count = enabled_count;
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_tracking_result),
                        (void **)&b.result));
    *b.result = (litryn_tracking_result){.allocator = allocator, .expansion = request->expansion};
    litryn_result status = litryn_vector_init(
        &b.result->lines, allocator, sizeof(litryn_tracking_line), _Alignof(litryn_tracking_line));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->opportunities, allocator,
                                    sizeof(litryn_tracking_opportunity),
                                    _Alignof(litryn_tracking_opportunity));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->adjustments, allocator,
                                    sizeof(litryn_tracking_adjustment),
                                    _Alignof(litryn_tracking_adjustment));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.scales, allocator, sizeof(scale), _Alignof(scale));
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    litryn_vector_destroy(&b.scales);
    if (status != LITRYN_OK || b.report.outcome != LITRYN_TRACKING_READY)
    {
        litryn_tracking_destroy(b.result);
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

void litryn_tracking_destroy(litryn_tracking_result *r)
{
    if (!r)
    {
        return;
    }
    litryn_vector_destroy(&r->adjustments);
    litryn_vector_destroy(&r->opportunities);
    litryn_vector_destroy(&r->lines);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_tracking_result));
}

litryn_result litryn_tracking_get(const litryn_tracking_result *r, litryn_tracking_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_tracking_view){.expansion = r->expansion,
                                  .lines = r->lines.data,
                                  .line_count = r->lines.length,
                                  .opportunities = r->opportunities.data,
                                  .opportunity_count = r->opportunities.length,
                                  .adjustments = r->adjustments.data,
                                  .adjustment_count = r->adjustments.length};
    return LITRYN_OK;
}

litryn_result litryn_tracking_build_view(litryn_allocator a, const litryn_tracking_request *q,
                                         const litryn_line_compose_view *c,
                                         const litryn_justification_view *j,
                                         const litryn_font_expansion_view *e,
                                         litryn_tracking_report *out)
{
    return build_masked(a, q, c, j, e, out, NULL, 0);
}

litryn_result litryn_tracking_build_selected(litryn_allocator a, const litryn_tracking_request *q,
                                             const bool *enabled, size_t count,
                                             litryn_tracking_report *out)
{
    if (!q || !q->expansion)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_font_expansion_view e;
    litryn_justification_view j;
    litryn_line_compose_view c;
    TRY(litryn_font_expansion_get(q->expansion, &e));
    TRY(litryn_justification_get(e.justification, &j));
    TRY(litryn_line_compose_get(j.composition, &c));
    return build_masked(a, q, &c, &j, &e, out, enabled, count);
}
