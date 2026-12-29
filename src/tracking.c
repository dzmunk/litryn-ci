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
    litryn_font_expansion_view untracked;
    size_t overfull_lines;
};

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

/* The line's clusters its end suppresses (trailing spaces), [*suppressed_first, *suppressed_end):
 * one run of them, or none (SIZE_MAX, 0). */
static litryn_result suppressed_range(builder *b, size_t li, size_t *suppressed_first,
                                      size_t *suppressed_end)
{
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
    return LITRYN_OK;
}

static litryn_result describe(builder *b, size_t ci, litryn_tracking_cluster *out)
{
    const litryn_line_compose_view *v = &b->composed;
    const litryn_line_compose_cluster cv = litryn_line_compose_cluster_at(v, ci);
    const litryn_line_compose_cluster *c = &cv;
    const litryn_line_compose_run *r = litryn_line_compose_run_at(v, c->run).record;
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
                                 .natural_advance = m.advance};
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
    const litryn_line_compose_line l_at = litryn_line_compose_line_at(&b->composed, li);
    const litryn_line_compose_line *l = &l_at;
    if (b->enabled && l->paragraph >= b->enabled_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(suppressed_range(b, li, &first, &end));
    const bool enabled = b->request->policy && (!b->enabled || b->enabled[l->paragraph]);
    /* Each cluster is described once, into the request's right side, and moves to its left. */
    litryn_tracking_policy_request q = {.paragraph = l->paragraph,
                                        .typesetting = b->composed.typesetting};
    size_t previous = SIZE_MAX;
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
        TRY(describe(b, ci, &q.right));
        if (previous != SIZE_MAX)
        {
            litryn_tracking_capacity capacity = {0};
            if (enabled)
            {
                ++b->report.work.policy_calls;
                TRY(b->request->policy(b->request->policy_user, &q, &capacity));
            }
            if (!litryn_tracking_capacity_valid(capacity))
            {
                b->report.outcome = LITRYN_TRACKING_INVALID_POLICY;
                b->report.line = li;
                b->report.opportunity = b->result ? b->result->opportunities.length : 0;
                return LITRYN_OK;
            }
            TRY(add(line->total_stretch, capacity.stretch, &line->total_stretch));
            TRY(add(line->total_shrink, capacity.shrink, &line->total_shrink));
            if (b->result)
            {
                litryn_tracking_opportunity o = {.line = li,
                                                 .left_cluster = previous,
                                                 .right_cluster = ci,
                                                 .left = q.left,
                                                 .right = q.right,
                                                 .adjustable = capacity.adjustable,
                                                 .stretch = capacity.stretch,
                                                 .shrink = capacity.shrink};
                TRY(litryn_vector_append(&b->result->opportunities, &o, 1));
            }
            ++b->report.work.opportunities;
            b->report.work.adjustable_opportunities += capacity.adjustable;
        }
        previous = ci;
        q.left = q.right;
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
        const litryn_line_compose_line line = litryn_line_compose_line_at(&b->composed, li);
        bool eligible =
            (line.end == LITRYN_LINEFLOW_SOFT_WRAP || spaced.justified) && line.display_length;
        if (eligible)
        {
            if (e->residual != target - e->final_advance)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            ++b->report.work.eligible_lines;
            TRY(discover(b, &l));
            if (b->report.outcome != LITRYN_TRACKING_READY)
            {
                return LITRYN_OK;
            }
            TRY(distribute(b, &l));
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
        b->result->overfull_lines += l.overfull;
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

litryn_result litryn_tracking_line_totals(const litryn_tracking_request *q,
                                          const litryn_line_compose_view *c,
                                          const litryn_justification_view *j, size_t li,
                                          litryn_layout_unit *stretch, litryn_layout_unit *shrink,
                                          litryn_tracking_report *out)
{
    if (!q || !c || !j || !stretch || !shrink || !out || li >= c->line_count || li >= j->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.request = q,
                 .composed = *c,
                 .spacing = *j,
                 .report = {.line = SIZE_MAX, .opportunity = SIZE_MAX}};
    b.spacing_reader = (litryn_justification_reader){.view = &b.spacing};
    litryn_tracking_line l = {.input_line = li};
    const litryn_justification_line spaced = litryn_justification_line_at(&b.spacing_reader, li);
    /* A justified last or forced line (`full-justify`) is spaced as a soft line is. */
    if ((litryn_line_compose_line_at(c, li).end == LITRYN_LINEFLOW_SOFT_WRAP || spaced.justified) &&
        litryn_line_compose_line_at(c, li).display_length)
    {
        ++b.report.work.eligible_lines;
        if (q->policy)
        {
            TRY(discover(&b, &l));
        }
    }
    *stretch = l.total_stretch;
    *shrink = l.total_shrink;
    *out = b.report;
    return LITRYN_OK;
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
    if (!ev || ev->line_count != jv->line_count || ev->line_count != cv->line_count)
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
    if (!request->policy)
    {
        /* No boundary can move. Borrow the expansion's own records and totals. */
        b.result->untracked = *ev;
        b.result->overfull_lines = ev->overfull_lines;
        b.report.result = b.result;
        *out = b.report;
        return LITRYN_OK;
    }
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
        status = build(&b);
    }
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
                                  .records = r->lines.data,
                                  .untracked = r->untracked.justification ? &r->untracked : NULL,
                                  .overfull_lines = r->overfull_lines,
                                  .line_count = r->untracked.line_count + r->lines.length,
                                  .opportunities = r->opportunities.data,
                                  .opportunity_count = r->opportunities.length,
                                  .adjustments = r->adjustments.data,
                                  .adjustment_count = r->adjustments.length};
    return LITRYN_OK;
}

static litryn_result build_view(litryn_allocator a, const litryn_tracking_request *q,
                                const litryn_line_compose_view *c,
                                const litryn_justification_view *j,
                                const litryn_font_expansion_view *e, litryn_tracking_report *out)
{
    return build_masked(a, q, c, j, e, out, NULL, 0);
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
    return build_view(allocator, request, &cv, &jv, &ev, out);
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
