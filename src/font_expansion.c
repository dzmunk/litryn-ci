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
    bool keepable;
    litryn_allocator allocator;
    const litryn_justification_result *justification;
    litryn_vector lines, opportunities, adjustments;
    litryn_line_directory directory;
    size_t kept_lines;
};

/* The adjustments among n that scale. */
static size_t expanded(const litryn_font_expansion_adjustment *a, size_t n)
{
    size_t count = 0;
    for (size_t i = 0; i < n; ++i)
    {
        count += a[i].advance_delta != 0;
    }
    return count;
}

typedef struct builder
{
    const litryn_font_expansion_request *request;
    litryn_font_expansion_result *result;
    litryn_font_expansion_report report;
    size_t overfull; /* In the fresh records of this build. */
    const bool *enabled;
    size_t enabled_count;
    litryn_justification_view spacing;
    litryn_justification_reader spacing_reader;
    litryn_line_compose_view composed;
    litryn_line_chunk *chunk; /* A kept result's: one reference while building. */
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

/* One line of this build's records, numbered from this build's first. */
static litryn_result line_body(builder *b, size_t li)
{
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
    const litryn_font_expansion_adjustment *adjustments = b->result->adjustments.data;
    for (size_t i = line.first_adjustment; i < b->result->adjustments.length; ++i)
    {
        TRY(add(check, adjustments[i].advance_delta, &check));
    }
    if (check != line.final_advance || check < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    line.residual = eligible ? input->target_advance - line.final_advance : 0;
    line.expanded = line.applied_expansion != 0;
    line.underfull = eligible && line.residual > 0;
    line.overfull = line.final_advance > input->target_advance;
    b->overfull += line.overfull;
    line.opportunity_count = b->result->opportunities.length - line.first_opportunity;
    line.adjustment_count = b->result->adjustments.length - line.first_adjustment;
    if (line.opportunity_count > b->report.work.peak_opportunities)
    {
        b->report.work.peak_opportunities = line.opportunity_count;
    }
    TRY(litryn_vector_append(&b->result->lines, &line, 1));
    ++b->report.work.lines;
    return LITRYN_OK;
}

/* A composition take gives us corresponding paragraphs. The same slice of
 * the same justification chunk proves every line's expansion input, including
 * opportunities. Clip at either spacing boundary and at the expansion piece.
 * Each directory is in paragraph order, skipping paragraphs with no lines. */
static bool kept(const builder *b, size_t *run, size_t i, const litryn_line_segment *spaced,
                 litryn_line_piece *piece)
{
    const litryn_font_expansion_reuse *u = b->request->reuse;
    if (!u || b->enabled || !spaced->chunk || !litryn_font_expansion_keepable(u->previous))
    {
        return false;
    }
    const size_t was = litryn_line_compose_earlier(u->takes, u->take_count, run, spaced->paragraph);
    size_t k;
    litryn_line_segment earlier;
    if (was == SIZE_MAX ||
        !litryn_justification_paragraph(u->previous->justification, was, &k, &earlier) ||
        earlier.chunk != spaced->chunk || earlier.lines != spaced->lines ||
        k >= u->previous->directory.segment_count)
    {
        return false;
    }
    litryn_justification_view old;
    if (litryn_justification_get(u->previous->justification, &old) != LITRYN_OK)
    {
        return false;
    }
    const litryn_line_piece *now = litryn_line_piece_at(b->spacing.directory, i);
    const litryn_line_piece *then = litryn_line_piece_at(old.directory, k);
    const litryn_line_piece *scaled = litryn_line_piece_at(&u->previous->directory, k);
    const litryn_line_segment g = litryn_line_piece_read(scaled, k);
    if (now->from + (i - now->first) != then->from + (k - then->first) ||
        g.first_line != earlier.first_line || g.line_count != spaced->line_count ||
        g.first_cluster != earlier.first_cluster || g.first_fragment != earlier.first_fragment)
    {
        return false;
    }
    const litryn_line_compose_take *take = &u->takes[*run];
    size_t count = take->count - (was - take->earlier);
    const size_t remaining[] = {now->count - (i - now->first), then->count - (k - then->first),
                                scaled->count - (k - scaled->first)};
    for (size_t n = 0; n < 3; ++n)
    {
        if (count > remaining[n])
        {
            count = remaining[n];
        }
    }
    *piece = *scaled;
    piece->from += k - scaled->first;
    piece->count = count;
    piece->paragraph += spaced->paragraph - was;
    piece->line += spaced->first_line - g.first_line;
    piece->cluster += now->cluster - then->cluster;
    piece->fragment += now->fragment - then->fragment;
    piece->opportunity -= g.first_opportunity;
    piece->adjustment -= g.first_adjustment;
    return true;
}

static litryn_result build(builder *b)
{
    if (!b->request->reuse && !b->request->keep)
    {
        /* Nothing to keep: the lines in order, one segment when finished. */
        for (size_t li = 0; li < b->spacing.line_count; ++li)
        {
            TRY(line_body(b, li));
            if (b->report.outcome != LITRYN_FONT_EXPANSION_READY)
            {
                return LITRYN_OK;
            }
        }
        b->report.work.adjustments = b->result->adjustments.length;
        return LITRYN_OK;
    }
    size_t opportunities = 0;
    size_t adjustments = 0;
    size_t run = 0;
    /* Justification already partitioned the lines into paragraphs. */
    for (size_t i = 0; i < b->spacing.segment_count; ++i)
    {
        const litryn_line_segment segment = litryn_line_segment_at(b->spacing.directory, i);
        const litryn_line_segment *spaced = &segment;
        const size_t li = spaced->first_line;
        const size_t end = li + spaced->line_count;
        litryn_line_piece piece;
        if (kept(b, &run, i, spaced, &piece))
        {
            piece.opportunity += opportunities;
            piece.adjustment += adjustments;
            const litryn_line_segment *rows = piece.chunk->segments.data;
            const litryn_line_segment *last = &rows[piece.from + piece.count - 1];
            const size_t lines = piece.line + last->first_line + last->line_count - li;
            TRY(litryn_line_piece_append(&b->result->directory, piece));
            b->report.work.lines += lines;
            b->result->kept_lines += lines;
            if (piece.count > 1)
            {
                ++b->report.work.shared_ranges;
                b->report.work.shared_lines += lines;
            }
            opportunities = piece.opportunity + last->first_opportunity + last->opportunity_count;
            adjustments = piece.adjustment + last->first_adjustment + last->adjustment_count;
            i += piece.count - 1;
            continue;
        }
        const size_t overfull = b->overfull;
        for (size_t k = li; k < end; ++k)
        {
            TRY(line_body(b, k));
            if (b->report.outcome != LITRYN_FONT_EXPANSION_READY)
            {
                return LITRYN_OK;
            }
        }
        litryn_line_segment g = {
            .overfull_lines = b->overfull - overfull,
            .line_count = b->result->lines.length,
            .opportunity_count = b->result->opportunities.length,
            .adjustment_count = b->result->adjustments.length,
            /* Lines, clusters and fragments are numbered as here; the records' own
             * opportunities and adjustments from this build's first. */
            .opportunity_delta = opportunities,
            .adjustment_delta = adjustments,
            .adjusted = expanded(b->result->adjustments.data, b->result->adjustments.length)};
        g.paragraph = spaced->paragraph;
        g.first_line = li;
        g.first_opportunity = opportunities;
        g.first_adjustment = adjustments;
        g.first_cluster = spaced->first_cluster;
        g.first_fragment = spaced->first_fragment;
        opportunities += g.opportunity_count;
        adjustments += g.adjustment_count;
        TRY(litryn_line_chunk_add(&b->result->directory, b->chunk, &b->result->lines,
                                  &b->result->opportunities, &b->result->adjustments, &g));
        b->result->lines.length = 0;
        b->result->opportunities.length = 0;
        b->result->adjustments.length = 0;
    }
    b->report.work.adjustments = adjustments;
    return LITRYN_OK;
}

/* A build that keeps nothing and is not kept: one segment of the result's own records, numbered
 * as here (none when there is no line). */
static void segment_fresh(builder *b)
{
    litryn_font_expansion_result *r = b->result;
    if (r->lines.length)
    {
        const litryn_line_segment g = {.overfull_lines = b->overfull,
                                       .lines = r->lines.data,
                                       .opportunities = r->opportunities.data,
                                       .adjustments = r->adjustments.data,
                                       .line_count = r->lines.length,
                                       .opportunity_count = r->opportunities.length,
                                       .adjustment_count = r->adjustments.length,
                                       .first_cluster = SIZE_MAX,
                                       .first_fragment = SIZE_MAX,
                                       .adjusted =
                                           expanded(r->adjustments.data, r->adjustments.length)};
        r->directory.one = g;
        r->directory.segment_count = 1;
        r->directory.adjusted = g.adjusted;
        r->directory.overfull = g.overfull_lines;
        r->keepable = false;
    }
}

static litryn_result
build_masked(litryn_allocator allocator, const litryn_font_expansion_request *request,
             const litryn_line_compose_view *cv, const litryn_justification_view *jv,
             litryn_font_expansion_report *out, const bool *enabled, size_t enabled_count)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !cv || !jv || !out ||
        (enabled && (request->reuse || request->keep)))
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
    *b.result = (litryn_font_expansion_result){.references = 1,
                                               .keepable = true,
                                               .allocator = allocator,
                                               .justification = request->justification};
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
        status =
            litryn_line_directory_init(&b.result->directory, allocator,
                                       request->keep || request->reuse ? 64 * 1024 : 0, &b.chunk);
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_FONT_EXPANSION_READY && !b.chunk)
    {
        segment_fresh(&b);
    }
    litryn_line_chunk_release(b.chunk); /* Its segments hold it. */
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
    const litryn_line_directory *directory = &r->directory;
    const size_t n = directory->segment_count;
    litryn_line_segment tail;
    const litryn_line_segment *last = NULL;
    if (n)
    {
        tail = litryn_line_segment_at(directory, n - 1);
        last = &tail;
    }
    *out = (litryn_font_expansion_view){
        .justification = r->justification,
        .overfull_lines = r->directory.overfull,
        .line_count = last ? last->first_line + last->line_count : 0,
        .opportunity_count = last ? last->first_opportunity + last->opportunity_count : 0,
        .adjustment_count = last ? last->first_adjustment + last->adjustment_count : 0,
        .directory = directory,
        .segment_count = n,
        .lines = directory->flat ? r->lines.data : NULL,
        .opportunities = directory->flat ? r->opportunities.data : NULL,
        .adjustments = directory->flat ? r->adjustments.data : NULL};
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

size_t litryn_font_expansion_kept_lines(const litryn_font_expansion_result *r)
{
    return r ? r->kept_lines : 0;
}

size_t litryn_font_expansion_expanded_fragments(const litryn_font_expansion_result *r)
{
    return r ? r->directory.adjusted : 0;
}

bool litryn_font_expansion_allocated_by(const litryn_font_expansion_result *r, litryn_allocator a)
{
    return r && r->allocator.user == a.user && r->allocator.allocate == a.allocate &&
           r->allocator.deallocate == a.deallocate;
}

bool litryn_font_expansion_keepable(const litryn_font_expansion_result *r)
{
    return r && r->keepable;
}

void litryn_font_expansion_retain(litryn_font_expansion_result *r)
{
    ++r->references;
}

static bool same_key(const litryn_typesetting_key *a, const litryn_typesetting_key *b)
{
    return a->family.offset == b->family.offset && a->family.length == b->family.length &&
           a->language.offset == b->language.offset && a->language.length == b->language.length &&
           a->weight == b->weight && a->width == b->width && a->style == b->style &&
           litryn_typesetting_same_features(a, b) && litryn_typesetting_same_tracking(a, b) &&
           litryn_typesetting_same_position(a, b) && litryn_typesetting_same_transform(a, b) &&
           a->size.absolute.numerator == b->size.absolute.numerator &&
           a->size.absolute.denominator == b->size.absolute.denominator &&
           a->size.absolute.negative == b->size.absolute.negative &&
           a->size.em.numerator == b->size.em.numerator &&
           a->size.em.denominator == b->size.em.denominator &&
           a->size.em.negative == b->size.em.negative;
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
            !same_key(&p.key, &q.key) || p.face.value != q.face.value ||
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
