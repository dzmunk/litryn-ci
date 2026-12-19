#include "font_expansion_internal.h"
#include "fragment_measure.h"
#include "integer_ratio.h"
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static litryn_result add(int64_t a, int64_t b, int64_t *out)
{
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

static litryn_result capacity(litryn_layout_unit width, litryn_u32 ppm, litryn_layout_unit *out)
{
    litryn_u64 quotient;
    litryn_u64 remainder;
    TRY(litryn_integer_product_ratio((litryn_u64)width, ppm, UINT64_C(1000000), &quotient,
                                     &remainder));
    if (quotient > INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (int64_t)quotient;
    return LITRYN_OK;
}

bool litryn_expansion_limit_valid(litryn_font_expansion_limit limit)
{
    return (limit.adjustable || (!limit.stretch_ppm && !limit.shrink_ppm)) &&
           limit.shrink_ppm < UINT32_C(1000000);
}

litryn_result litryn_expansion_capacity(litryn_layout_unit width, litryn_font_expansion_limit limit,
                                        litryn_layout_unit *stretch, litryn_layout_unit *shrink)
{
    if (width < 0 || !litryn_expansion_limit_valid(limit))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(capacity(width, limit.stretch_ppm, stretch));
    return capacity(width, limit.shrink_ppm, shrink);
}

litryn_result litryn_expansion_analyze_fragment(const litryn_font_expansion_policy_request *q,
                                                litryn_font_expansion_policy_fn policy, void *user,
                                                litryn_font_expansion_opportunity *o, bool *valid)
{
    litryn_font_expansion_limit limit = {0};
    if (policy)
    {
        TRY(policy(user, q, &limit));
    }
    *valid = litryn_expansion_limit_valid(limit);
    if (!*valid)
    {
        return LITRYN_OK;
    }
    o->adjustable = limit.adjustable;
    o->stretch_ppm = limit.stretch_ppm;
    o->shrink_ppm = limit.shrink_ppm;
    return litryn_expansion_capacity(q->base_advance, limit, &o->stretch, &o->shrink);
}

litryn_result litryn_font_expansion_visit_view(const litryn_line_compose_view *v,
                                               const litryn_justification_view *spacing, size_t li,
                                               litryn_font_expansion_policy_fn policy,
                                               void *policy_user, litryn_expansion_visit_fn visit,
                                               void *user, litryn_font_expansion_line *line,
                                               litryn_font_expansion_report *report)
{
    if (!litryn_line_compose_line_at(v, li).display_length)
    {
        return LITRYN_OK;
    }
    const litryn_line_compose_line input_at = litryn_line_compose_line_at(v, li);
    const litryn_line_compose_line *input = &input_at;
    litryn_justification_reader reader = {.view = spacing};
    const litryn_justification_line justified_line = litryn_justification_line_at(&reader, li);
    const litryn_justification_line *justified = &justified_line;
    /* A soft line, or a justified last or forced one (`full-justify`). */
    if (litryn_line_compose_line_at(v, li).end != LITRYN_LINEFLOW_SOFT_WRAP &&
        !justified->justified)
    {
        return LITRYN_OK;
    }
    size_t suffix = v->cluster_count;
    for (size_t i = 0; i < justified->adjustment_count; ++i)
    {
        const litryn_spacing_adjustment adjustment =
            litryn_justification_adjustment_at(&reader, justified->first_adjustment + i);
        const litryn_spacing_adjustment *a = &adjustment;
        if (a->kind == LITRYN_SPACING_LINE_END_SUPPRESSION && a->cluster < suffix)
        {
            suffix = a->cluster;
        }
    }
    litryn_layout_unit total_base = 0;
    for (size_t ri = input->first_run; ri < input->first_run + input->run_count;)
    {
        const litryn_line_compose_run_ref run_ref = litryn_line_compose_run_at(v, ri);
        const litryn_line_compose_run *run = run_ref.record;
        size_t end = ri + 1;
        while (end < input->first_run + input->run_count &&
               litryn_line_compose_run_at(v, end).measurement_fragment ==
                   run_ref.measurement_fragment)
        {
            const litryn_line_compose_run *part = litryn_line_compose_run_at(v, end).record;
            if (part->key.family.offset != run->key.family.offset ||
                part->key.family.length != run->key.family.length ||
                part->key.language.offset != run->key.language.offset ||
                part->key.language.length != run->key.language.length ||
                !litryn_typesetting_same_features(&part->key, &run->key) ||
                !litryn_typesetting_same_tracking(&part->key, &run->key) ||
                !litryn_typesetting_same_position(&part->key, &run->key) ||
                !litryn_typesetting_same_transform(&part->key, &run->key) ||
                part->key.weight != run->key.weight || part->key.width != run->key.width ||
                part->key.style != run->key.style ||
                part->key.size.absolute.numerator != run->key.size.absolute.numerator ||
                part->key.size.absolute.denominator != run->key.size.absolute.denominator ||
                part->key.size.absolute.negative != run->key.size.absolute.negative ||
                part->key.size.em.numerator != run->key.size.em.numerator ||
                part->key.size.em.denominator != run->key.size.em.denominator ||
                part->key.size.em.negative != run->key.size.em.negative ||
                part->face.value != run->face.value ||
                memcmp(part->script.tag, run->script.tag, 4) != 0 ||
                part->shaping_direction != run->shaping_direction ||
                part->units_per_em != run->units_per_em || part->capabilities != run->capabilities)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            ++end;
        }
        size_t first = run_ref.first_cluster;
        const litryn_line_compose_run_ref last = litryn_line_compose_run_at(v, end - 1);
        size_t after = last.first_cluster + last.record->cluster_count;
        size_t retained_end = after < suffix ? after : suffix;
        size_t count = retained_end > first ? retained_end - first : 0;
        ++report->work.fragments;
        report->work.suppressed_clusters_excluded += after - first - count;
        ri = end;
        if (!count)
        {
            continue;
        }
        litryn_fragment_measurement m;
        TRY(litryn_fragment_measure(v, run, first, count, count, &m));
        report->work.glyphs_inspected += m.glyphs_inspected;
        litryn_font_expansion_opportunity o = {.line = li,
                                               .measurement_fragment = run_ref.measurement_fragment,
                                               .first_cluster = first,
                                               .cluster_count = count,
                                               .key = run->key,
                                               .face = run->face,
                                               .script = run->script,
                                               .shaping_direction = run->shaping_direction,
                                               .units_per_em = run->units_per_em,
                                               .design_advance = m.design_advance,
                                               .base_advance = m.advance};
        TRY(add(total_base, o.base_advance, &total_base));
        for (size_t ci = first; ci < first + count; ++ci)
        {
            const litryn_line_compose_cluster cv = litryn_line_compose_cluster_at(v, ci);
            const litryn_line_compose_cluster *c = &cv;
            for (size_t mi = 0; mi < c->mapping_count; ++mi)
            {
                const litryn_line_compose_mapping mv =
                    litryn_line_compose_mapping_at(v, c->first_mapping + mi);
                const litryn_line_compose_mapping *map = &mv;
                ++report->work.mappings_inspected;
                if (map->display_start >= c->display_start + c->display_length ||
                    map->display_start + map->display_length <= c->display_start)
                {
                    continue;
                }
                switch (map->origin)
                {
                    case LITRYN_LINE_DISCRETIONARY_ORIGINAL:
                        o.origin_mask |= LITRYN_FONT_EXPANSION_ORIGINAL;
                        break;
                    case LITRYN_LINE_DISCRETIONARY_REPLACEMENT:
                        o.origin_mask |= LITRYN_FONT_EXPANSION_REPLACEMENT;
                        break;
                    case LITRYN_LINE_DISCRETIONARY_INSERTION:
                        o.origin_mask |= LITRYN_FONT_EXPANSION_INSERTION;
                        break;
                }
            }
        }
        litryn_font_expansion_policy_request q = {.paragraph =
                                                      litryn_line_compose_line_at(v, li).paragraph,
                                                  .linebreak = v->linebreak,
                                                  .key = o.key,
                                                  .face = o.face,
                                                  .script = o.script,
                                                  .shaping_direction = o.shaping_direction,
                                                  .units_per_em = o.units_per_em,
                                                  .origin_mask = o.origin_mask,
                                                  .design_advance = o.design_advance,
                                                  .base_advance = o.base_advance};
        bool valid;
        /* An inline object is a fixed box (LANGUAGE §5): it never expands. */
        report->work.policy_calls += policy != NULL && !run->object;
        TRY(litryn_expansion_analyze_fragment(&q, run->object ? NULL : policy, policy_user, &o,
                                              &valid));
        if (!valid)
        {
            report->outcome = LITRYN_FONT_EXPANSION_INVALID_POLICY;
            report->line = li;
            report->opportunity = report->work.opportunities;
            report->measurement_fragment = o.measurement_fragment;
            return LITRYN_OK;
        }
        TRY(add(line->total_stretch, o.stretch, &line->total_stretch));
        TRY(add(line->total_shrink, o.shrink, &line->total_shrink));
        if (visit)
        {
            TRY(visit(user, &o));
        }
        ++report->work.opportunities;
        report->work.adjustable_opportunities += o.adjustable;
    }
    /* Fixed letter spacing and desired spacing (LANGUAGE §6) are in the line's width but never
     * expanded. */
    litryn_layout_unit fixed = 0;
    size_t last = SIZE_MAX;
    TRY(litryn_fixed_tracking_line(v, input->first_run, input->run_count, &fixed, &last));
    TRY(add(fixed, input->desired_advance, &fixed));
    if ((fixed > 0 && total_base > INT64_MAX - fixed) ||
        (fixed < 0 && total_base < INT64_MIN - fixed))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (total_base + fixed != justified->effective_natural_advance)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}
