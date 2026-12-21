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

/* Pooled storage of a chunk: each paragraph's lines, opportunities and adjustments contiguous in
 * one block, so a kept result holds exactly its records (no doubled growth, no copy to shrink). */
typedef struct chunk_block
{
    struct chunk_block *next;
    size_t size, used; /* Bytes of the block after its header. */
} chunk_block;

enum
{
    CHUNK_BLOCK = 64 * 1024,
    RECORD_ALIGN = 8
};

/* The records a kept build made, numbered as it numbered them; shared by every result that keeps
 * a segment of them, freed with the last reference. */
struct litryn_font_expansion_chunk
{
    litryn_allocator allocator;
    size_t references;
    chunk_block *blocks; /* Newest first. */
};

struct litryn_font_expansion_result
{
    litryn_allocator allocator;
    const litryn_justification_result *justification;
    /* This build's records when it is not kept (a kept build's are copied into its chunk a
     * paragraph at a time, these its scratch), then its segments by paragraph, each with one
     * reference on its chunk if it has one. */
    litryn_vector lines, opportunities, adjustments;
    /* The segments: `one` when there is a single one, else the vector. */
    litryn_vector segments;
    litryn_font_expansion_segment one;
    size_t segment_count;
    bool flat; /* Every segment is this build's own, numbered as it is here. */
    size_t kept_lines;
    size_t overfull_lines;
    size_t expanded_fragments; /* See litryn_font_expansion_expanded_fragments. */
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

static litryn_font_expansion_segment *segments_of(const litryn_font_expansion_result *r)
{
    return r->segment_count == 1 ? (litryn_font_expansion_segment *)&r->one
                                 : (litryn_font_expansion_segment *)r->segments.data;
}

/* A segment being made: kept from the reuse, or this build's records from these offsets. */
typedef struct segment_part
{
    litryn_font_expansion_segment segment;
    size_t line_at, opportunity_at, adjustment_at;
    bool fresh;
} segment_part;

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
    litryn_vector parts;
    litryn_font_expansion_chunk *chunk; /* A kept result's: one reference while building. */
} builder;

static void chunk_release(const litryn_font_expansion_chunk *c)
{
    litryn_font_expansion_chunk *m = (litryn_font_expansion_chunk *)(void *)c;
    if (m && !--m->references)
    {
        for (chunk_block *k = m->blocks; k;)
        {
            chunk_block *next = k->next;
            litryn_deallocate(m->allocator, k, sizeof(*k) + k->size, _Alignof(chunk_block));
            k = next;
        }
        litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_font_expansion_chunk));
    }
}

static size_t round_up(size_t n)
{
    return (n + RECORD_ALIGN - 1) / RECORD_ALIGN * RECORD_ALIGN;
}

/* Copies a paragraph's records into the chunk, contiguous, and points the segment at them. */
static litryn_result chunk_place(litryn_font_expansion_chunk *c, const litryn_vector *lines,
                                 const litryn_vector *opportunities,
                                 const litryn_vector *adjustments, litryn_font_expansion_segment *g)
{
    if (lines->length > SIZE_MAX / 4 / sizeof(litryn_font_expansion_line) ||
        opportunities->length > SIZE_MAX / 4 / sizeof(litryn_font_expansion_opportunity) ||
        adjustments->length > SIZE_MAX / 4 / sizeof(litryn_font_expansion_adjustment))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t lb = lines->length * sizeof(litryn_font_expansion_line);
    const size_t ob = opportunities->length * sizeof(litryn_font_expansion_opportunity);
    const size_t ab = adjustments->length * sizeof(litryn_font_expansion_adjustment);
    const size_t need = round_up(lb) + round_up(ob) + round_up(ab);
    chunk_block *k = c->blocks;
    if (!k || k->size - k->used < need)
    {
        const size_t size = need > CHUNK_BLOCK ? need : CHUNK_BLOCK;
        TRY(litryn_allocate(c->allocator, sizeof(*k) + size, _Alignof(chunk_block), (void **)&k));
        *k = (chunk_block){.next = c->blocks, .size = size};
        c->blocks = k;
    }
    unsigned char *at = (unsigned char *)(k + 1) + k->used;
    {
        litryn_font_expansion_line *to = (litryn_font_expansion_line *)(void *)at;
        const litryn_font_expansion_line *from = lines->data;
        for (size_t i = 0; i < lines->length; ++i)
        {
            to[i] = from[i];
        }
    }
    g->lines = (const litryn_font_expansion_line *)(void *)at;
    at += round_up(lb);
    {
        litryn_font_expansion_opportunity *to = (litryn_font_expansion_opportunity *)(void *)at;
        const litryn_font_expansion_opportunity *from = opportunities->data;
        for (size_t i = 0; i < opportunities->length; ++i)
        {
            to[i] = from[i];
        }
    }
    g->opportunities = (const litryn_font_expansion_opportunity *)(void *)at;
    at += round_up(ob);
    {
        litryn_font_expansion_adjustment *to = (litryn_font_expansion_adjustment *)(void *)at;
        const litryn_font_expansion_adjustment *from = adjustments->data;
        for (size_t i = 0; i < adjustments->length; ++i)
        {
            to[i] = from[i];
        }
    }
    g->adjustments = (const litryn_font_expansion_adjustment *)(void *)at;
    k->used += need;
    g->chunk = c;
    return LITRYN_OK;
}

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

/* The earlier result's segment this paragraph keeps, or NULL: its justification segment `spaced`
 * (this result's lines [li, end)) must be the earlier one's, taken by reference. */
static const litryn_font_expansion_segment *kept(const builder *b, size_t *run, size_t paragraph,
                                                 const litryn_justification_segment *spaced,
                                                 size_t li, size_t end)
{
    const litryn_font_expansion_reuse *u = b->request->reuse;
    const size_t was =
        u ? litryn_line_compose_earlier(u->takes, u->take_count, run, paragraph) : SIZE_MAX;
    if (!u || b->enabled || was >= u->earlier_paragraphs || spaced->first_line != li ||
        spaced->line_count != end - li)
    {
        return NULL;
    }
    const size_t k = u->segment_of[was];
    const size_t j = u->spacing_of[was];
    if (k == SIZE_MAX || j == SIZE_MAX)
    {
        return NULL;
    }
    const litryn_justification_segment *held = &u->spacing[j];
    const litryn_font_expansion_segment *g = &u->segments[k];
    const bool same = held->chunk && spaced->chunk == held->chunk && spaced->lines == held->lines &&
                      g->line_count == end - li &&
                      (g->first_cluster == SIZE_MAX) == (spaced->first_cluster == SIZE_MAX) &&
                      (g->first_fragment == SIZE_MAX) == (spaced->first_fragment == SIZE_MAX);
    return same ? g : NULL;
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
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(&b->composed);
    for (size_t li = 0; li < b->spacing.line_count;)
    {
        const size_t paragraph = litryn_line_compose_read_paragraph(&lines, li);
        size_t end = li + 1;
        while (end < b->spacing.line_count &&
               litryn_line_compose_read_paragraph(&lines, end) == paragraph)
        {
            ++end;
        }
        const litryn_justification_segment *spaced =
            litryn_justification_seek(&b->spacing_reader, 0, li);
        const litryn_font_expansion_segment *was = kept(b, &run, paragraph, spaced, li, end);
        segment_part x = {0};
        if (was)
        {
            /* Its records as numbered there, moved as far as the paragraph moved. */
            x.segment = *was;
            x.segment.line_delta += li - was->first_line;
            x.segment.opportunity_delta += opportunities - was->first_opportunity;
            x.segment.adjustment_delta += adjustments - was->first_adjustment;
            x.segment.cluster_delta +=
                spaced->first_cluster == SIZE_MAX ? 0 : spaced->first_cluster - was->first_cluster;
            x.segment.fragment_delta += spaced->first_fragment == SIZE_MAX
                                            ? 0
                                            : spaced->first_fragment - was->first_fragment;
            b->report.work.lines += end - li;
            b->result->kept_lines += end - li;
        }
        else
        {
            const size_t overfull = b->overfull;
            x.fresh = true;
            x.line_at = b->result->lines.length;
            x.opportunity_at = b->result->opportunities.length;
            x.adjustment_at = b->result->adjustments.length;
            for (size_t k = li; k < end; ++k)
            {
                TRY(line_body(b, k));
                if (b->report.outcome != LITRYN_FONT_EXPANSION_READY)
                {
                    return LITRYN_OK;
                }
            }
            x.segment = (litryn_font_expansion_segment){
                .overfull_lines = b->overfull - overfull,
                .line_count = b->result->lines.length - x.line_at,
                .opportunity_count = b->result->opportunities.length - x.opportunity_at,
                .adjustment_count = b->result->adjustments.length - x.adjustment_at,
                /* Lines, clusters and fragments are numbered as here; the records' own
                 * opportunities and adjustments from this build's first. */
                .opportunity_delta = opportunities - x.opportunity_at,
                .adjustment_delta = adjustments - x.adjustment_at,
                .expanded_fragments =
                    expanded((const litryn_font_expansion_adjustment *)b->result->adjustments.data +
                                 x.adjustment_at,
                             b->result->adjustments.length - x.adjustment_at)};
            if (b->chunk)
            {
                /* Into the chunk; the vectors are this paragraph's scratch (its records were
                 * numbered from their start, the deltas above). */
                TRY(chunk_place(b->chunk, &b->result->lines, &b->result->opportunities,
                                &b->result->adjustments, &x.segment));
                x.fresh = false;
                b->result->lines.length = 0;
                b->result->opportunities.length = 0;
                b->result->adjustments.length = 0;
            }
        }
        x.segment.first_line = li;
        x.segment.first_opportunity = opportunities;
        x.segment.first_adjustment = adjustments;
        x.segment.first_cluster = spaced->first_cluster;
        x.segment.first_fragment = spaced->first_fragment;
        opportunities += x.segment.opportunity_count;
        adjustments += x.segment.adjustment_count;
        TRY(litryn_vector_append(&b->parts, &x, 1));
        li = end;
    }
    b->report.work.adjustments = adjustments;
    return LITRYN_OK;
}

static litryn_result segments_reserve(litryn_font_expansion_result *r, size_t n)
{
    return n > 1 ? litryn_vector_reserve_exact(&r->segments, n) : LITRYN_OK;
}

/* Appends a segment (reserved), with one reference on its chunk. */
static void segments_add(litryn_font_expansion_result *r, size_t n,
                         const litryn_font_expansion_segment *g)
{
    litryn_font_expansion_chunk_retain(g->chunk);
    r->overfull_lines += g->overfull_lines;
    r->expanded_fragments += g->expanded_fragments;
    if (n == 1)
    {
        r->one = *g;
    }
    else
    {
        (void)litryn_vector_append(&r->segments, g, 1);
    }
    ++r->segment_count;
}

/* A build that keeps nothing and is not kept: one segment of the result's own records, numbered
 * as here (none when there is no line). */
static void segment_fresh(builder *b)
{
    litryn_font_expansion_result *r = b->result;
    if (r->lines.length)
    {
        const litryn_font_expansion_segment g = {
            .overfull_lines = b->overfull,
            .lines = r->lines.data,
            .opportunities = r->opportunities.data,
            .adjustments = r->adjustments.data,
            .line_count = r->lines.length,
            .opportunity_count = r->opportunities.length,
            .adjustment_count = r->adjustments.length,
            .first_cluster = SIZE_MAX,
            .first_fragment = SIZE_MAX,
            .expanded_fragments = expanded(r->adjustments.data, r->adjustments.length)};
        segments_add(r, 1, &g);
    }
    r->flat = true;
}

/* A build that keeps segments or is kept: its parts in order, the fresh ones (of a result that
 * is not kept) pointing into this build's records. */
static litryn_result segment(builder *b)
{
    litryn_font_expansion_result *r = b->result;
    const segment_part *x = b->parts.data;
    const size_t n = b->parts.length;
    const litryn_vector *lv = &r->lines;
    const litryn_vector *ov = &r->opportunities;
    const litryn_vector *av = &r->adjustments;
    litryn_result s = segments_reserve(r, n);
    bool flat = true;
    for (size_t i = 0; s == LITRYN_OK && i < n; ++i)
    {
        litryn_font_expansion_segment g = x[i].segment;
        if (x[i].fresh)
        {
            g.chunk = NULL;
            g.lines = (const litryn_font_expansion_line *)lv->data + x[i].line_at;
            g.opportunities =
                (const litryn_font_expansion_opportunity *)ov->data + x[i].opportunity_at;
            g.adjustments = (const litryn_font_expansion_adjustment *)av->data + x[i].adjustment_at;
        }
        flat &= x[i].fresh;
        segments_add(r, n, &g);
    }
    r->flat = flat;
    return s;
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
    *b.result = (litryn_font_expansion_result){.allocator = allocator,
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
        status = litryn_vector_init(&b.result->segments, allocator,
                                    sizeof(litryn_font_expansion_segment),
                                    _Alignof(litryn_font_expansion_segment));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.parts, allocator, sizeof(segment_part), _Alignof(segment_part));
    }
    if (status == LITRYN_OK && request->keep)
    {
        status = litryn_allocate(allocator, sizeof(*b.chunk), _Alignof(litryn_font_expansion_chunk),
                                 (void **)&b.chunk);
        if (status == LITRYN_OK)
        {
            *b.chunk = (litryn_font_expansion_chunk){.allocator = allocator, .references = 1};
        }
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_FONT_EXPANSION_READY)
    {
        if (request->reuse || request->keep)
        {
            status = segment(&b);
        }
        else
        {
            segment_fresh(&b);
        }
    }
    chunk_release(b.chunk); /* Its segments hold it. */
    litryn_vector_destroy(&b.parts);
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
    if (!r)
    {
        return;
    }
    litryn_vector_destroy(&r->adjustments);
    litryn_vector_destroy(&r->opportunities);
    litryn_vector_destroy(&r->lines);
    const litryn_font_expansion_segment *segments = segments_of(r);
    for (size_t i = 0; i < r->segment_count; ++i)
    {
        chunk_release(segments[i].chunk);
    }
    litryn_vector_destroy(&r->segments);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_font_expansion_result));
}

litryn_result litryn_font_expansion_get(const litryn_font_expansion_result *r,
                                        litryn_font_expansion_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_font_expansion_segment *g = segments_of(r);
    const size_t n = r->segment_count;
    const litryn_font_expansion_segment *last = n ? &g[n - 1] : NULL;
    *out = (litryn_font_expansion_view){
        .justification = r->justification,
        .overfull_lines = r->overfull_lines,
        .line_count = last ? last->first_line + last->line_count : 0,
        .opportunity_count = last ? last->first_opportunity + last->opportunity_count : 0,
        .adjustment_count = last ? last->first_adjustment + last->adjustment_count : 0,
        .segments = g,
        .segment_count = n,
        .lines = r->flat ? r->lines.data : NULL,
        .opportunities = r->flat ? r->opportunities.data : NULL,
        .adjustments = r->flat ? r->adjustments.data : NULL};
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
    return r ? r->expanded_fragments : 0;
}

bool litryn_font_expansion_allocated_by(const litryn_font_expansion_result *r, litryn_allocator a)
{
    return r && r->allocator.user == a.user && r->allocator.allocate == a.allocate &&
           r->allocator.deallocate == a.deallocate;
}

bool litryn_font_expansion_keepable(const litryn_font_expansion_result *r)
{
    const litryn_font_expansion_segment *g = r ? segments_of(r) : NULL;
    for (size_t i = 0; r && i < r->segment_count; ++i)
    {
        if (!g[i].chunk)
        {
            return false;
        }
    }
    return r != NULL;
}

void litryn_font_expansion_chunk_retain(const litryn_font_expansion_chunk *c)
{
    if (c)
    {
        ++((litryn_font_expansion_chunk *)(void *)c)->references;
    }
}

void litryn_font_expansion_chunk_release(const litryn_font_expansion_chunk *c)
{
    chunk_release(c);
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
