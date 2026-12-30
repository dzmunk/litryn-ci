#include "font_expansion.h"
#include "font_expansion_internal.h"
#include "integer_ratio.h"
#include "litryn/vector.h"

#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

struct litryn_font_expansion_result
{
    size_t references;
    litryn_allocator allocator;
    const litryn_justification_result *justification;
    litryn_vector lines, opportunities, adjustments; /* Of the directory's streams. */
    litryn_line_directory directory;
};

typedef struct builder
{
    const litryn_font_expansion_request *request;
    litryn_font_expansion_result *result;
    litryn_font_expansion_report report;
    const bool *enabled;
    size_t enabled_count;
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

static litryn_u64 gcd(litryn_u64 a, litryn_u64 b)
{
    while (b)
    {
        litryn_u64 remainder = a % b;
        a = b;
        b = remainder;
    }
    return a;
}

static litryn_result append_opportunity(void *user, const litryn_font_expansion_opportunity *o)
{
    builder *b = user;
    return litryn_vector_append(&b->result->opportunities, o, 1);
}

static litryn_result distribute(builder *b, litryn_font_expansion_line *line)
{
    bool shrink = line->requested_residual < 0;
    /* Lower residual is the difference of two nonnegative signed layout units. */
    litryn_u64 wanted = (litryn_u64)(shrink ? -line->requested_residual : line->requested_residual);
    litryn_u64 available = (litryn_u64)(shrink ? line->total_shrink : line->total_stretch);
    litryn_u64 amount = wanted < available ? wanted : available;
    if (!amount)
    {
        return LITRYN_OK;
    }
    b->report.work.shrink_lines += shrink;
    b->report.work.stretch_lines += !shrink;
    litryn_u64 cumulative = 0;
    litryn_u64 previous = 0;
    const litryn_font_expansion_opportunity *ops = b->result->opportunities.data;
    for (size_t i = line->first_opportunity; i < b->result->opportunities.length; ++i)
    {
        const litryn_font_expansion_opportunity *o = &ops[i];
        litryn_u64 c = (litryn_u64)(shrink ? o->shrink : o->stretch);
        if (!c)
        {
            continue;
        }
        cumulative += c; /* Every prefix bounded by checked nonnegative total. */
        litryn_u64 quotient;
        litryn_u64 remainder;
        TRY(litryn_integer_product_ratio(amount, cumulative, available, &quotient, &remainder));
        litryn_u64 part = quotient - previous;
        previous = quotient;
        if (part > c || !o->base_advance)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!part)
        {
            continue;
        }
        int64_t delta = shrink ? -(int64_t)part : (int64_t)part;
        int64_t extent;
        TRY(add(o->base_advance, delta, &extent));
        if (extent <= 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_u64 divisor = gcd((litryn_u64)extent, (litryn_u64)o->base_advance);
        litryn_font_expansion_adjustment a = {.line = line->input_line,
                                              .opportunity = i,
                                              .measurement_fragment = o->measurement_fragment,
                                              .first_cluster = o->first_cluster,
                                              .cluster_count = o->cluster_count,
                                              .base_advance = o->base_advance,
                                              .advance_delta = delta,
                                              .scale_numerator = (litryn_u64)extent / divisor,
                                              .scale_denominator =
                                                  (litryn_u64)o->base_advance / divisor};
        TRY(litryn_vector_append(&b->result->adjustments, &a, 1));
        TRY(add(line->applied_expansion, delta, &line->applied_expansion));
        b->report.work.expanded_clusters += o->cluster_count;
    }
    if (previous != amount || cumulative != available)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

/* Line li's records, the last of their streams: a litryn_line_make_fn. */
static litryn_result line_body(void *user, size_t li)
{
    builder *b = user;
    const litryn_justification_line input_line =
        litryn_justification_line_at(&b->spacing_reader, li);
    const litryn_justification_line *input = &input_line;
    if (b->enabled && litryn_line_compose_line_at(&b->composed, li).paragraph >= b->enabled_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_font_expansion_line line = {.input_line = li,
                                       .justified_advance = input->final_advance,
                                       .requested_residual = input->residual,
                                       .first_opportunity = b->result->opportunities.length,
                                       .first_adjustment = b->result->adjustments.length};
    /* A justified last or forced line (`full-justify`) scales as a soft line does. */
    bool eligible =
        (litryn_line_compose_line_at(&b->composed, li).end == LITRYN_LINEFLOW_SOFT_WRAP ||
         input->justified) &&
        litryn_line_compose_line_at(&b->composed, li).display_length != 0;
    if (eligible)
    {
        ++b->report.work.eligible_lines;
        /* Without a policy every capacity is zero: no slice can scale, so none is published. */
        if (b->request->policy)
        {
            TRY(litryn_font_expansion_visit_view(
                &b->composed, &b->spacing, li,
                b->enabled && !b->enabled[litryn_line_compose_line_at(&b->composed, li).paragraph]
                    ? NULL
                    : b->request->policy,
                b->request->policy_user, append_opportunity, b, &line, &b->report));
            if (b->report.outcome != LITRYN_FONT_EXPANSION_READY)
            {
                return LITRYN_OK;
            }
            TRY(distribute(b, &line));
        }
    }
    TRY(add(line.justified_advance, line.applied_expansion, &line.final_advance));
    int64_t check = line.justified_advance;
    size_t expanded = 0; /* The slices it scales. */
    const litryn_font_expansion_adjustment *adjustments = b->result->adjustments.data;
    for (size_t i = line.first_adjustment; i < b->result->adjustments.length; ++i)
    {
        TRY(add(check, adjustments[i].advance_delta, &check));
        expanded += adjustments[i].advance_delta != 0;
    }
    if (check != line.final_advance || check < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    line.residual = eligible ? input->target_advance - line.final_advance : 0;
    line.expanded = line.applied_expansion != 0;
    line.underfull = eligible && line.residual > 0;
    line.overfull = line.final_advance > input->target_advance;
    line.opportunity_count = b->result->opportunities.length - line.first_opportunity;
    line.adjustment_count = b->result->adjustments.length - line.first_adjustment;
    if (line.opportunity_count > b->report.work.peak_opportunities)
    {
        b->report.work.peak_opportunities = line.opportunity_count;
    }
    ++b->report.work.lines;
    TRY(litryn_vector_append(&b->result->lines, &line, 1));
    return litryn_line_directory_add(&b->result->directory, expanded, line.overfull);
}

static litryn_result build(builder *b)
{
    const litryn_font_expansion_reuse *u = b->request->reuse;
    litryn_line_directory *d = &b->result->directory;
    litryn_line_reuse taken = {0};
    if (u)
    {
        litryn_justification_view was;
        TRY(litryn_justification_get(u->previous->justification, &was));
        taken = (litryn_line_reuse){.from = &u->previous->directory,
                                    .now = b->spacing.composition,
                                    .then = was.composition,
                                    .takes = u->takes,
                                    .take_count = u->take_count};
    }
    TRY(litryn_line_directory_build(d, b->spacing.line_count, &taken, line_body, b));
    b->report.work.adjustments = d->total[LITRYN_LINE_STREAM_ADJUSTMENTS];
    b->report.work.kept_ranges = d->ranges;
    b->report.work.kept_lines = d->taken;
    return LITRYN_OK;
}

static litryn_result
build_masked(litryn_allocator allocator, const litryn_font_expansion_request *request,
             const litryn_line_compose_view *cv, const litryn_justification_view *jv,
             litryn_font_expansion_report *out, const bool *enabled, size_t enabled_count)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !cv || !jv || !out ||
        (enabled && (request->reuse || request->keep)) ||
        (request->reuse && !litryn_font_expansion_keepable(request->reuse->previous)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {
        .request = request,
        .composed = *cv,
        .spacing = *jv,
        .report = {.line = SIZE_MAX, .opportunity = SIZE_MAX, .measurement_fragment = SIZE_MAX}};
    if (enabled && enabled_count != b.composed.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b.enabled = enabled;
    b.enabled_count = enabled_count;
    b.spacing_reader = (litryn_justification_reader){.view = &b.spacing};
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_font_expansion_result),
                        (void **)&b.result));
    *b.result = (litryn_font_expansion_result){
        .references = 1, .allocator = allocator, .justification = request->justification};
    litryn_result status =
        litryn_vector_init(&b.result->lines, allocator, sizeof(litryn_font_expansion_line),
                           _Alignof(litryn_font_expansion_line));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->opportunities, allocator,
                                    sizeof(litryn_font_expansion_opportunity),
                                    _Alignof(litryn_font_expansion_opportunity));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->adjustments, allocator,
                                    sizeof(litryn_font_expansion_adjustment),
                                    _Alignof(litryn_font_expansion_adjustment));
    }
    if (status == LITRYN_OK)
    {
        litryn_vector *const streams[] = {&b.result->lines, &b.result->opportunities,
                                          &b.result->adjustments};
        status = litryn_line_directory_init(&b.result->directory, allocator, streams,
                                            request->keep || request->reuse);
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    if (status != LITRYN_OK || b.report.outcome != LITRYN_FONT_EXPANSION_READY)
    {
        litryn_font_expansion_destroy(b.result);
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

void litryn_font_expansion_destroy(litryn_font_expansion_result *r)
{
    if (!r || --r->references)
    {
        return;
    }
    litryn_vector_destroy(&r->adjustments);
    litryn_vector_destroy(&r->opportunities);
    litryn_vector_destroy(&r->lines);
    litryn_line_directory_destroy(&r->directory);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_font_expansion_result));
}

litryn_result litryn_font_expansion_get(const litryn_font_expansion_result *r,
                                        litryn_font_expansion_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_directory *d = &r->directory;
    *out = (litryn_font_expansion_view){
        .justification = r->justification,
        .overfull_lines = d->overfull,
        .line_count = d->total[LITRYN_LINE_STREAM_LINES],
        .opportunity_count = d->total[LITRYN_LINE_STREAM_OPPORTUNITIES],
        .adjustment_count = d->total[LITRYN_LINE_STREAM_ADJUSTMENTS],
        .directory = d,
        .lines = r->lines.data,
        .opportunities = r->opportunities.data,
        .adjustments = r->adjustments.data};
    return LITRYN_OK;
}

litryn_result litryn_font_expansion_build(litryn_allocator allocator,
                                          const litryn_font_expansion_request *request,
                                          litryn_font_expansion_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->justification || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_justification_view jv;
    litryn_line_compose_view cv;
    TRY(litryn_justification_get(request->justification, &jv));
    TRY(litryn_line_compose_get(jv.composition, &cv));
    return build_masked(allocator, request, &cv, &jv, out, NULL, 0);
}

litryn_result litryn_font_expansion_build_selected(litryn_allocator a,
                                                   const litryn_font_expansion_request *q,
                                                   const bool *enabled, size_t count,
                                                   litryn_font_expansion_report *out)
{
    if (!q || !q->justification)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_justification_view j;
    litryn_line_compose_view c;
    TRY(litryn_justification_get(q->justification, &j));
    TRY(litryn_line_compose_get(j.composition, &c));
    return build_masked(a, q, &c, &j, out, enabled, count);
}

size_t litryn_font_expansion_expanded_fragments(const litryn_font_expansion_result *r)
{
    return r ? r->directory.adjusted : 0;
}

bool litryn_font_expansion_allocated_by(const litryn_font_expansion_result *r, litryn_allocator a)
{
    return r && litryn_allocator_same(r->allocator, a);
}

bool litryn_font_expansion_keepable(const litryn_font_expansion_result *r)
{
    return r && (!r->directory.flat || !r->directory.total[LITRYN_LINE_STREAM_LINES]);
}

void litryn_font_expansion_retain(litryn_font_expansion_result *r)
{
    ++r->references;
}

bool litryn_font_expansion_equal(const litryn_font_expansion_result *x,
                                 const litryn_font_expansion_result *y)
{
    litryn_font_expansion_view a;
    litryn_font_expansion_view b;
    if (litryn_font_expansion_get(x, &a) != LITRYN_OK ||
        litryn_font_expansion_get(y, &b) != LITRYN_OK || a.line_count != b.line_count ||
        a.overfull_lines != b.overfull_lines || a.opportunity_count != b.opportunity_count ||
        a.adjustment_count != b.adjustment_count)
    {
        return false;
    }
    litryn_font_expansion_reader ra = {.view = &a};
    litryn_font_expansion_reader rb = {.view = &b};
    for (size_t i = 0; i < a.line_count; ++i)
    {
        const litryn_font_expansion_line p = litryn_font_expansion_line_at(&ra, i);
        const litryn_font_expansion_line q = litryn_font_expansion_line_at(&rb, i);
        if (p.input_line != q.input_line || p.first_opportunity != q.first_opportunity ||
            p.opportunity_count != q.opportunity_count ||
            p.first_adjustment != q.first_adjustment || p.adjustment_count != q.adjustment_count ||
            p.justified_advance != q.justified_advance ||
            p.requested_residual != q.requested_residual || p.total_stretch != q.total_stretch ||
            p.total_shrink != q.total_shrink || p.applied_expansion != q.applied_expansion ||
            p.final_advance != q.final_advance || p.residual != q.residual ||
            p.expanded != q.expanded || p.underfull != q.underfull || p.overfull != q.overfull)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.opportunity_count; ++i)
    {
        const litryn_font_expansion_opportunity p = litryn_font_expansion_opportunity_at(&ra, i);
        const litryn_font_expansion_opportunity q = litryn_font_expansion_opportunity_at(&rb, i);
        if (p.line != q.line || p.measurement_fragment != q.measurement_fragment ||
            p.first_cluster != q.first_cluster || p.cluster_count != q.cluster_count ||
            !litryn_typesetting_key_alike(&p.key, &q.key) || p.face.value != q.face.value ||
            memcmp(p.script.tag, q.script.tag, sizeof(p.script.tag)) != 0 ||
            p.shaping_direction != q.shaping_direction || p.units_per_em != q.units_per_em ||
            p.origin_mask != q.origin_mask || p.design_advance != q.design_advance ||
            p.base_advance != q.base_advance || p.adjustable != q.adjustable ||
            p.stretch_ppm != q.stretch_ppm || p.shrink_ppm != q.shrink_ppm ||
            p.stretch != q.stretch || p.shrink != q.shrink)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.adjustment_count; ++i)
    {
        const litryn_font_expansion_adjustment p = litryn_font_expansion_adjustment_at(&ra, i);
        const litryn_font_expansion_adjustment q = litryn_font_expansion_adjustment_at(&rb, i);
        if (p.line != q.line || p.opportunity != q.opportunity ||
            p.measurement_fragment != q.measurement_fragment ||
            p.first_cluster != q.first_cluster || p.cluster_count != q.cluster_count ||
            p.base_advance != q.base_advance || p.advance_delta != q.advance_delta ||
            p.scale_numerator != q.scale_numerator || p.scale_denominator != q.scale_denominator)
        {
            return false;
        }
    }
    return true;
}
