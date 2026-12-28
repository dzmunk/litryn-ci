#include "lineflow_internal.h"
#include "tab_stop.h"
#include <SheenBidi/SheenBidi.h>
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* An inline object's run (LANGUAGE §5) counts one unit, its one cluster's, whose magnitude is
 * the object's width (`object`, zero for text): its glyph advances nothing. */
typedef struct run_measure
{
    litryn_layout_unit size, object;
    int64_t total;
    litryn_u64 before, after, allowance;
    bool backward; /* Some cluster advances less than nothing. */
} run_measure;

typedef struct cluster_measure
{
    int64_t before, after;
} cluster_measure;

typedef struct point
{
    size_t run;
    int64_t prefix;
    litryn_u64 distance;
    bool aligned;
} point;

/* Fixed letter spacing (LANGUAGE §6) before a cluster of a paragraph: the sum of the amounts of
 * the paragraph's tracked clusters before it, one plus the last tracked one's index (zero for
 * none), and how many of its clusters before it belong to runs that ask for some. */
typedef struct tracking_point
{
    int64_t sum;
    size_t last, asked;
} tracking_point;

/* Desired spacing (LANGUAGE §6) before a cluster of a paragraph: the word spacing of the
 * paragraph's clusters before it and the letter spacing of its pairs that start before it. */
typedef struct desired_point
{
    int64_t word, letter;
} desired_point;

typedef struct candidate
{
    point position;
    size_t next_safe, next_deferred;
    bool deferred;
    /* On a paragraph's first candidate: every candidate of the paragraph has its position. They
     * are measured when a segment or selection first reaches the paragraph, so a plan composed
     * whole, which selects nothing, and a search of one paragraph measure no other paragraph's
     * opportunities. */
    bool positioned;
    litryn_lineflow_reshape_reason reason;
} candidate;

/* Two operation-local range-maximum indexes answer furthest-fitting without a
 * quadratic rescan after every wrap. Fixed-width radix ordering; no recursion. */
typedef struct entry
{
    size_t group, candidate;
    litryn_u64 key;
} entry;

typedef struct index_table
{
    litryn_vector entries, maxima;
} index_table;

struct litryn_flow_engine
{
    litryn_allocator allocator;
    litryn_layout_unit measure;
    litryn_linebreak_view breaks;
    litryn_linebreak_paragraph break_at; /* Paragraph cursor of opportunity reads (opportunity). */
    litryn_typesetting_view text;
    litryn_lineflow_work work;
    litryn_vector runs, clusters, candidates, scratch, radix_scratch;
    index_table prefix_index, distance_index;
    size_t bidi_paragraph;
    /* The last paragraph asked whether it is plain left-to-right, plus one (zero none). */
    size_t plain_paragraph;
    bool plain;
    /* Byte to cluster directory (litryn_flow_index_boundaries): bucket i starts at i << shift. */
    litryn_vector boundary_buckets;
    size_t boundary_last;
    unsigned boundary_shift;
    bool boundaries_indexed;
    SBAlgorithmRef algorithm;
    SBParagraphRef bidi;

    /* What the index's widths lack (LANGUAGE §6) of the paragraph whose clusters are [first, past),
     * made when a query reaches another's (tracking_of, desired_of): a point at each cluster and
     * one past them, none where no run of the paragraph asks for any. `negative`: some run asks for
     * less than none. */
    struct
    {
        size_t first, past;
        litryn_vector points; /* tracking_point. */
        int64_t floor;        /* The least amount a tracked cluster takes, or zero. */
        bool negative;
    } tracking;

    struct
    {
        litryn_desired_fn fn; /* NULL: the text has none. */
        void *user;
        size_t first, past, first_run;
        litryn_vector points; /* desired_point. */
        litryn_vector runs;   /* litryn_desired_spacing, of each run from first_run. */
        bool negative;
    } desired;

    /* The allowance of a text run depends on its size, units per em and this engine's measure. */
    struct
    {
        litryn_layout_unit size;
        litryn_u32 units_per_em;
        litryn_u64 allowance;
    } known[8];

    size_t known_count, known_next;
    /* Measured when first read (litryn_flow_create_lazy): each paragraph's
     * runs, clusters and candidates the first time a query reaches them, `prepared` holding
     * one flag per paragraph. A search that takes most paragraphs' plans from a store reads only
     * the paragraphs it searches. */
    bool lazy;
    litryn_vector prepared;
    size_t prepared_count; /* Paragraphs prepared. */
};

typedef litryn_flow_engine builder;

/* Opportunity `i` of the analysis. */
static litryn_linebreak_opportunity opportunity(builder *b, size_t i)
{
    return litryn_linebreak_opportunity_at(&b->breaks, &b->break_at, i);
}

static litryn_result add_signed(int64_t a, int64_t c, int64_t *out)
{
    if ((c > 0 && a > INT64_MAX - c) || (c < 0 && a < INT64_MIN - c))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + c;
    return LITRYN_OK;
}

static litryn_result difference(int64_t end, int64_t start, int64_t *out)
{
    if ((start < 0 && end > INT64_MAX + start) || (start > 0 && end < INT64_MIN + start))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = end - start;
    return LITRYN_OK;
}

static litryn_result magnitude(int64_t advance, const run_measure *m,
                               const litryn_typesetting_run_view *run, litryn_layout_unit *out)
{
    if (run->record->object)
    {
        *out = advance ? m->object : 0; /* Before its one cluster, or after it. */
        return LITRYN_OK;
    }
    litryn_layout_unit scaled;
    TRY(litryn_layout_scale_advance(advance, m->size, run->record->units_per_em, &scaled));
    if (scaled == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = scaled < 0 ? -scaled : scaled;
    return LITRYN_OK;
}

static litryn_u64 signed_key(int64_t value)
{
    return (litryn_u64)value ^ (UINT64_C(1) << 63);
}

/* Largest design magnitude fitting the measure; a fixed 64-step inverse of the
 * same rounded scale. Includes INT64_MIN's magnitude, without negating it. */
static litryn_u64 allowance(const run_measure *m, const litryn_typesetting_run_view *run,
                            litryn_layout_unit budget)
{
    litryn_u64 low = 0;
    litryn_u64 high = UINT64_C(1) << 63;
    while (low < high)
    {
        litryn_u64 mid = low + (high - low) / 2 + 1;
        int64_t signed_mid = mid == (UINT64_C(1) << 63) ? INT64_MIN : -(int64_t)mid;
        litryn_layout_unit width;
        if (magnitude(signed_mid, m, run, &width) == LITRYN_OK && width <= budget)
        {
            low = mid;
        }
        else
        {
            high = mid - 1;
        }
    }
    return low;
}

/* A run's place in its paragraph, its total measured: from *distance, the width of the runs before
 * it in the paragraph, which it advances. Distances restart at each paragraph, since a line, a
 * segment and every measure between two points lie in one. */
static litryn_result run_distance(run_measure *m, const litryn_typesetting_run_view *run,
                                  litryn_u64 *distance)
{
    litryn_layout_unit width;
    TRY(magnitude(m->total, m, run, &width));
    if ((litryn_u64)width > UINT64_MAX - *distance)
    {
        return LITRYN_ERROR_LIMIT;
    }
    m->before = *distance;
    *distance += (litryn_u64)width;
    m->after = *distance;
    return LITRYN_OK;
}

/* The same calculation fills a whole story or one paragraph on demand.
 * Storage for every addressed slot is reserved before the first measurement. */
static litryn_result measurements(builder *b, size_t first, size_t past)
{
    litryn_u64 distance = 0;
    size_t paragraph = SIZE_MAX;
    const size_t capacity = sizeof(b->known) / sizeof(b->known[0]);
    for (size_t i = first; i < past; ++i)
    {
        const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(&b->text, i);
        const litryn_typesetting_run_view *run = &run_at;
        if (run->paragraph != paragraph)
        {
            paragraph = run->paragraph;
            distance = 0;
        }
        run_measure m = {0};
        TRY(litryn_layout_from_length(run->record->key.size, &m.size));
        if (run->record->object && run->record->math)
        {
            TRY(litryn_layout_from_span(run->record->math_start, run->record->math_end, &m.object));
            if (run->record->cluster_count != 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else if (run->record->object)
        {
            if (!run->record->object_margin) /* A margin note's cell is empty. */
            {
                TRY(litryn_layout_from_length(run->record->object_width, &m.object));
            }
            if (m.object < 0 || run->record->cluster_count != 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (run->record->units_per_em == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t k = 0;
        while (k < b->known_count && (b->known[k].size != m.size ||
                                      b->known[k].units_per_em != run->record->units_per_em))
        {
            ++k;
        }
        if (run->record->object)
        {
            m.allowance = m.object <= b->measure ? UINT64_C(1) << 63 : 0; /* As allowance(). */
        }
        else if (k == b->known_count)
        {
            k = b->known_count < capacity ? b->known_count++ : b->known_next++ % capacity;
            b->known[k].size = m.size;
            b->known[k].units_per_em = run->record->units_per_em;
            b->known[k].allowance = allowance(&m, run, b->measure);
        }
        if (!run->record->object)
        {
            m.allowance = b->known[k].allowance;
        }
        if (run->first_cluster > b->text.cluster_count ||
            run->record->cluster_count > b->text.cluster_count - run->first_cluster ||
            run->record->cluster_count > b->clusters.capacity - run->first_cluster)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        cluster_measure *out = b->clusters.data;
        /* Each cluster and its glyphs stay together, even across a
         * storage cut in the run. */
        litryn_typesetting_reader reader =
            litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_CLUSTERS);
        for (size_t j = 0; j < run->record->cluster_count; ++j)
        {
            const litryn_typesetting_piece *piece =
                litryn_typesetting_reader_piece(&reader, run->first_cluster + j);
            const litryn_typesetting_cluster c_value =
                litryn_typesetting_cluster_in(piece, run->first_cluster + j);
            const litryn_typesetting_cluster *c = &c_value;
            cluster_measure cm = {.before = m.total};
            for (size_t g = 0; g < c->glyph_count; ++g)
            {
                TRY(add_signed(m.total,
                               litryn_typesetting_glyph_in(piece, c->first_glyph + g).x_advance,
                               &m.total));
            }
            m.total += run->record->object; /* An object's one unit (run_measure). */
            b->work.glyph_advances += c->glyph_count;
            cm.after = m.total;
            m.backward |= cm.after < cm.before;
            out[run->first_cluster + j] = cm;
        }
        b->work.clusters_measured += run->record->cluster_count;
        TRY(run_distance(&m, run, &distance));
        ((run_measure *)b->runs.data)[i] = m;
        ++b->work.runs_measured;
    }
    return LITRYN_OK;
}

static void candidate_at(builder *b, size_t i, size_t *scalar, litryn_typesetting_reader *reader);
static litryn_result boundaries_index(builder *b, size_t *work);

/* A lazy engine's paragraph, measured as an eager one measures it (measurements, candidates): its
 * runs' clusters within each run, each run's total and its place in the paragraph, and its
 * opportunities' candidates. The measures are a cache of the immutable shaping, so the queries
 * that read them stay queries: they prepare through a pointer to the engine they were given. */
static litryn_result prepare(const builder *engine, size_t paragraph)
{
    builder *b = (builder *)engine;
    if (!b->lazy || paragraph >= b->prepared.length ||
        ((const unsigned char *)b->prepared.data)[paragraph])
    {
        return paragraph < b->text.paragraph_count || !b->lazy ? LITRYN_OK
                                                               : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_paragraph q_shaped =
        litryn_typesetting_paragraph_at(&b->text, paragraph);
    const litryn_typesetting_paragraph *q = &q_shaped;
    if (q->first_run > b->text.run_count || q->run_count > b->text.run_count - q->first_run)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(measurements(b, q->first_run, q->first_run + q->run_count));
    const litryn_linebreak_paragraph o_value = litryn_linebreak_paragraph_at(&b->breaks, paragraph);
    const litryn_linebreak_paragraph *o = &o_value;
    size_t scalar = q->first_scalar;
    litryn_typesetting_reader reader =
        litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_SCALARS);
    for (size_t i = o->first_opportunity; i < o->first_opportunity + o->opportunity_count; ++i)
    {
        candidate_at(b, i, &scalar, &reader);
    }
    ((unsigned char *)b->prepared.data)[paragraph] = 1;
    /* A search that comes to most paragraphs anyway has its boundaries found as an eager engine
     * finds them: once half are prepared the directory costs no more than they did. */
    if (++b->prepared_count * 2 >= b->text.paragraph_count && !b->boundaries_indexed &&
        b->text.cluster_count)
    {
        size_t work = 0;
        TRY(boundaries_index(b, &work));
        b->work.index_steps += work;
    }
    return LITRYN_OK;
}

static size_t cluster_lower(const builder *b, size_t boundary)
{
    size_t low = 0;
    size_t high = b->text.cluster_count;
    if (!b->boundaries_indexed)
    {
        return litryn_typesetting_cluster_lower(&b->text, boundary);
    }
    if (boundary > b->boundary_last)
    {
        return high;
    }
    const size_t bucket = boundary >> b->boundary_shift;
    const size_t *buckets = b->boundary_buckets.data;
    low = buckets[bucket];
    high = buckets[bucket + 1];
    /* The range lies in a paragraph or a few: the reader seeks its piece once or a few times. */
    litryn_typesetting_reader read = litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_CLUSTERS);
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        if (litryn_typesetting_cluster_in(litryn_typesetting_reader_piece(&read, mid), mid)
                .logical_start < boundary)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

/* The directory bounds the same lower_bound search; it stores no geometry. Bucket i starts at
 * i << shift, the last entry is the exclusive count sentinel. Its size follows the text, about one
 * bucket per four clusters (at least 256), so a lookup searches a few clusters rather than a fixed
 * fraction of the document. */
static litryn_result boundaries_index(builder *b, size_t *work)
{
    b->boundary_last =
        litryn_typesetting_cluster_at(&b->text, b->text.cluster_count - 1).logical_start;
    const size_t wanted = b->text.cluster_count / 4 > 256 ? b->text.cluster_count / 4 : 256;
    b->boundary_shift = 0;
    while ((b->boundary_last >> b->boundary_shift) >= wanted)
    {
        ++b->boundary_shift;
    }
    /* Buckets 0 to last >> shift, then the sentinel: at most `wanted` plus one. */
    const size_t count = (b->boundary_last >> b->boundary_shift) + 1;
    TRY(litryn_vector_reserve_exact(&b->boundary_buckets, count + 1));
    size_t *buckets = b->boundary_buckets.data;
    size_t cluster = 0;
    litryn_typesetting_reader reader =
        litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_CLUSTERS);
    for (size_t bucket = 0; bucket < count; ++bucket)
    {
        const size_t threshold = bucket << b->boundary_shift;
        while (cluster < b->text.cluster_count)
        {
            ++*work;
            if (litryn_typesetting_cluster_in(litryn_typesetting_reader_piece(&reader, cluster),
                                              cluster)
                    .logical_start >= threshold)
            {
                break;
            }
            ++cluster;
        }
        buckets[bucket] = cluster;
    }
    buckets[count] = b->text.cluster_count;
    b->boundary_buckets.length = count + 1;
    b->boundaries_indexed = true;
    return LITRYN_OK;
}

litryn_result litryn_flow_index_boundaries(litryn_flow_engine *b, size_t *visits)
{
    if (!b || !visits)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t work = 0;
    b->boundaries_indexed = false;
    /* A lazy engine finds a boundary's shaping piece first (cluster_lower): the directory would
     * read every cluster. */
    if (b->text.cluster_count && !b->lazy)
    {
        TRY(boundaries_index(b, &work));
    }
    *visits = work;
    return LITRYN_OK;
}

/* Whether index is cluster_lower(byte) and byte a cluster boundary, without a search. */
static bool found(const builder *b, size_t byte, size_t index)
{
    const size_t n = b->text.cluster_count;
    if (index > n ||
        (index < n && litryn_typesetting_cluster_at(&b->text, index).logical_start < byte))
    {
        return false;
    }
    if (index == 0)
    {
        return true;
    }
    const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(&b->text, index - 1);
    return c.logical_start < byte && c.logical_start + c.logical_length <= byte;
}

static litryn_result point_from(const builder *b, size_t boundary, size_t index, point *out)
{
    point p = {.run = LITRYN_LINEFLOW_NONE, .aligned = true};
    const cluster_measure *cm = b->clusters.data;
    const litryn_typesetting_cluster at = index < b->text.cluster_count
                                              ? litryn_typesetting_cluster_at(&b->text, index)
                                              : (litryn_typesetting_cluster){0};
    const bool before = index < b->text.cluster_count && at.logical_start == boundary;
    if (!before && !index)
    {
        *out = p;
        return LITRYN_OK;
    }
    const size_t selected = before ? index : index - 1;
    const litryn_typesetting_cluster c =
        before ? at : litryn_typesetting_cluster_at(&b->text, selected);
    if (c.run >= b->text.run_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_run_view source = litryn_typesetting_run_at(&b->text, c.run);
    TRY(prepare(b, source.paragraph));
    p.aligned = before || boundary >= c.logical_start + c.logical_length;
    p.run = c.run;
    p.prefix = before ? cm[selected].before : cm[selected].after;
    if (p.aligned)
    {
        const run_measure *m = &((const run_measure *)b->runs.data)[p.run];
        litryn_layout_unit width;
        TRY(magnitude(p.prefix, m, &source, &width));
        if ((litryn_u64)width > UINT64_MAX - m->before)
        {
            return LITRYN_ERROR_LIMIT;
        }
        p.distance = m->before + (litryn_u64)width;
    }
    *out = p;
    return LITRYN_OK;
}

static litryn_result point_at(const builder *b, size_t boundary, point *out)
{
    return point_from(b, boundary, cluster_lower(b, boundary), out);
}

/* Where run `run` starts, counted in paragraph `in`'s runs (run_distance): its own place there, or,
 * for the run after the paragraph's last, the next paragraph's first, the paragraph's end, where a
 * point at that end stands; false for any other run. */
static bool run_before_in(const builder *b, size_t run, size_t in, litryn_u64 *out)
{
    const run_measure *rm = b->runs.data;
    if (run >= b->text.run_count || in >= b->text.paragraph_count)
    {
        return false;
    }
    if (litryn_typesetting_run_at(&b->text, run).paragraph == in)
    {
        *out = rm[run].before;
        return true;
    }
    const litryn_typesetting_paragraph q_shaped = litryn_typesetting_paragraph_at(&b->text, in);
    const litryn_typesetting_paragraph *q = &q_shaped;
    if (!q->run_count || run != q->first_run + q->run_count)
    {
        return false;
    }
    *out = rm[run - 1].after;
    return true;
}

/* An aligned point's distance counted in paragraph `in`'s runs (run_before_in). A paragraph without
 * runs has one place, its start and end, where a point stands at the end of the run before it or at
 * the start of the run after it: 0. */
static bool distance_in(const builder *b, point p, size_t in, litryn_u64 *out)
{
    const run_measure *rm = b->runs.data;
    litryn_u64 before;
    if (p.run != LITRYN_LINEFLOW_NONE && in < b->text.paragraph_count &&
        !litryn_typesetting_paragraph_at(&b->text, in).run_count)
    {
        const size_t next = litryn_typesetting_paragraph_at(&b->text, in).first_run;
        *out = 0;
        return (p.run + 1 == next && p.distance == rm[p.run].after) ||
               (p.run == next && p.distance == rm[p.run].before);
    }
    if (p.run == LITRYN_LINEFLOW_NONE || !run_before_in(b, p.run, in, &before))
    {
        return false;
    }
    const litryn_u64 width = p.distance - rm[p.run].before;
    if (width > UINT64_MAX - before)
    {
        return false;
    }
    *out = before + width;
    return true;
}

static litryn_result width_between(const builder *b, point start, point end,
                                   litryn_layout_unit *out)
{
    if (!start.aligned || !end.aligned)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (start.run == LITRYN_LINEFLOW_NONE)
    {
        *out = 0;
        return LITRYN_OK;
    }
    const run_measure *m = &((const run_measure *)b->runs.data)[start.run];
    int64_t delta;
    TRY(difference(start.run == end.run ? end.prefix : m->total, start.prefix, &delta));
    litryn_layout_unit first;
    const litryn_typesetting_run_view source = litryn_typesetting_run_at(&b->text, start.run);
    TRY(magnitude(delta, m, &source, &first));
    litryn_u64 end_distance = 0;
    if (start.run != end.run && !distance_in(b, end, source.paragraph, &end_distance))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u64 rest = start.run == end.run ? 0 : end_distance - m->after;
    if (rest > (litryn_u64)(INT64_MAX - first))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = first + (litryn_layout_unit)rest;
    return LITRYN_OK;
}

litryn_result litryn_flow_visit_found(const litryn_flow_engine *b, size_t start, size_t first,
                                      size_t end, size_t last, litryn_shaped_fragment_fn visit,
                                      void *user)
{
    if (start > end || !visit || !found(b, start, first) || !found(b, end, last))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const cluster_measure *cm = b->clusters.data;
    const run_measure *rm = b->runs.data;
    while (first < last)
    {
        size_t ri = litryn_typesetting_cluster_at(&b->text, first).run;
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, ri);
        const litryn_typesetting_run_view *r = &r_at;
        TRY(prepare(b, r->paragraph));
        size_t after = r->first_cluster + r->record->cluster_count;
        if (after > last)
        {
            after = last;
        }
        litryn_shaped_fragment f = {.key = r->record->key,
                                    .face = r->record->face,
                                    .script = r->record->script,
                                    .shaping_direction = r->record->direction,
                                    .units_per_em = r->record->units_per_em,
                                    .origin_mask = 1};
        TRY(difference(cm[after - 1].after, cm[first].before, &f.design_advance));
        TRY(magnitude(f.design_advance, &rm[ri], r, &f.base_advance));
        if (r->record->object)
        {
            f.design_advance = 0; /* Its glyph's: its unit is the index's alone. */
        }
        TRY(visit(user, &f, ri));
        first = after;
    }
    return LITRYN_OK;
}

litryn_result litryn_flow_visit_fragments(const litryn_flow_engine *b, size_t start, size_t end,
                                          litryn_shaped_fragment_fn visit, void *user)
{
    size_t first = 0;
    size_t last = 0;
    if (start > end || !visit || !litryn_flow_cluster_find(b, start, &first) ||
        !litryn_flow_cluster_find(b, end, &last))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_flow_visit_found(b, start, first, end, last, visit, user);
}

static unsigned key_byte(entry e, size_t pass)
{
    return pass < 8 ? (unsigned)((e.key >> (8 * pass)) & 255U)
                    : (unsigned)((e.group >> (8 * (pass - 8))) & 255U);
}

static litryn_result index_build(builder *b, index_table *table)
{
    size_t n = table->entries.length;
    if (n == 0)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve(&b->radix_scratch, n));
    entry *a = table->entries.data;
    entry *tmp = b->radix_scratch.data;
    for (size_t pass = 0; pass < 8 + sizeof(size_t); ++pass)
    {
        size_t counts[256] = {0};
        for (size_t i = 0; i < n; ++i)
        {
            ++counts[key_byte(a[i], pass)];
        }
        size_t total = 0;
        for (size_t i = 0; i < 256; ++i)
        {
            size_t count = counts[i];
            counts[i] = total;
            total += count;
        }
        for (size_t i = 0; i < n; ++i)
        {
            tmp[counts[key_byte(a[i], pass)]++] = a[i];
        }
        entry *swap = a;
        a = tmp;
        tmp = swap;
    }
    if (a != table->entries.data)
    {
        memcpy(table->entries.data, a, n * sizeof(entry));
    }
    if (n > SIZE_MAX / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_reserve(&table->maxima, n * 2));
    size_t *tree = table->maxima.data;
    a = table->entries.data;
    for (size_t i = 0; i < n; ++i)
    {
        tree[n + i] = a[i].candidate + 1;
    }
    for (size_t i = n; i > 1; --i)
    {
        size_t j = i - 1;
        tree[j] = tree[j * 2] > tree[j * 2 + 1] ? tree[j * 2] : tree[j * 2 + 1];
    }
    return LITRYN_OK;
}

static size_t index_bound(builder *b, const index_table *table, size_t group, litryn_u64 key,
                          bool upper)
{
    const entry *a = table->entries.data;
    size_t low = 0;
    size_t high = table->entries.length;
    while (low < high)
    {
        ++b->work.index_steps;
        size_t mid = low + (high - low) / 2;
        if (a[mid].group < group ||
            (a[mid].group == group && (a[mid].key < key || (upper && a[mid].key == key))))
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

static size_t index_query(builder *b, const index_table *table, size_t group, litryn_u64 low,
                          litryn_u64 high)
{
    size_t n = table->entries.length;
    size_t first = index_bound(b, table, group, low, false) + n;
    size_t last = index_bound(b, table, group, high, true) + n;
    size_t best = 0;
    const size_t *tree = table->maxima.data;
    while (first < last)
    {
        ++b->work.index_steps;
        if (first & 1U)
        {
            if (tree[first] > best)
            {
                best = tree[first];
            }
            ++first;
        }
        if (last & 1U)
        {
            --last;
            if (tree[last] > best)
            {
                best = tree[last];
            }
        }
        first /= 2;
        last /= 2;
    }
    return best == 0 ? LITRYN_LINEFLOW_NONE : best - 1;
}

/* The last candidate from start fitting budget. With a join (litryn_flow_join) of start's run, the
 * first run's slice is measured with the patch's glyphs: |P + S| fits budget + W in design units,
 * so the prefix index is read about start.prefix - P, and the rest of the run is
 * magnitude(P + rest) - W. */
static size_t fitting(builder *b, point start, size_t minimum, litryn_layout_unit budget,
                      const litryn_flow_join *join)
{
    ++b->work.candidate_queries;
    if (start.run == LITRYN_LINEFLOW_NONE)
    {
        return LITRYN_LINEFLOW_NONE;
    }
    const run_measure *m = &((const run_measure *)b->runs.data)[start.run];
    const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(&b->text, start.run);
    const litryn_typesetting_run_view *run = &run_at;
    const bool joined = join && join->run == start.run && !run->record->object &&
                        !run->record->tab_space && !run->record->drop_cap;
    int64_t origin = start.prefix;
    litryn_layout_unit room = budget;
    if (joined && (difference(start.prefix, join->design, &origin) != LITRYN_OK ||
                   join->width < 0 || budget > INT64_MAX - join->width))
    {
        return LITRYN_LINEFLOW_NONE;
    }
    if (joined)
    {
        room = budget + join->width;
    }
    litryn_u64 key = signed_key(origin);
    litryn_u64 t = room == b->measure ? m->allowance : allowance(m, run, room);
    size_t best = index_query(b, &b->prefix_index, start.run, key < t ? 0 : key - t,
                              UINT64_MAX - key < t ? UINT64_MAX : key + t);
    if (best != LITRYN_LINEFLOW_NONE && best < minimum)
    {
        best = LITRYN_LINEFLOW_NONE;
    }
    int64_t delta;
    litryn_layout_unit remaining;
    if (difference(m->total, origin, &delta) == LITRYN_OK &&
        magnitude(delta, m, run, &remaining) == LITRYN_OK &&
        remaining - (joined ? join->width : 0) <= budget)
    {
        remaining -= joined ? join->width : 0;
        litryn_u64 available = (litryn_u64)(budget - remaining);
        litryn_u64 high = available > UINT64_MAX - m->after ? UINT64_MAX : m->after + available;
        size_t other = index_query(b, &b->distance_index, 0, 0, high);
        const candidate *c = b->candidates.data;
        if (other != LITRYN_LINEFLOW_NONE && other >= minimum &&
            c[other].position.run > start.run && (best == LITRYN_LINEFLOW_NONE || other > best))
        {
            best = other;
        }
    }
    return best;
}

/* Opportunity i's candidate, at its place in the candidates; *scalar is the first scalar not
 * before the last opportunity's boundary, in this paragraph or an earlier one. */
static void candidate_at(builder *b, size_t i, size_t *scalar, litryn_typesetting_reader *reader)
{
    const litryn_linebreak_opportunity o_value = opportunity(b, i);
    const litryn_linebreak_opportunity *o = &o_value;
    while (*scalar < b->text.scalar_count &&
           litryn_typesetting_scalar_in(litryn_typesetting_reader_piece(reader, *scalar), *scalar)
                   .logical_start < o->logical_boundary)
    {
        ++*scalar;
    }
    const litryn_typesetting_paragraph para =
        litryn_typesetting_paragraph_at(&b->text, o->paragraph);
    const bool shy = *scalar > para.first_scalar && para.scalar_count != 0 &&
                     litryn_typesetting_scalar_in(
                         litryn_typesetting_reader_piece(reader, *scalar - 1), *scalar - 1)
                             .value == 0x00ad;
    const candidate c = {.deferred = shy || o->safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE,
                         .reason =
                             shy ? LITRYN_LINEFLOW_SOFT_HYPHEN : LITRYN_LINEFLOW_UNSAFE_SHAPING};
    ((candidate *)b->candidates.data)[i] = c;
    ++b->work.opportunities;
    if (c.deferred)
    {
        ++b->work.deferred_candidates;
    }
    else
    {
        ++b->work.reusable_candidates;
    }
}

/* Every opportunity's candidate; a lazy engine's wait for their paragraph (prepare). */
static litryn_result candidates(builder *b)
{
    b->candidates.length = b->breaks.opportunity_count; /* Room reserved at creation. */
    if (b->lazy)
    {
        TRY(litryn_vector_reserve_exact(&b->prepared,
                                        b->text.paragraph_count ? b->text.paragraph_count : 1));
        memset(b->prepared.data, 0, b->text.paragraph_count);
        b->prepared.length = b->text.paragraph_count;
        return LITRYN_OK;
    }
    size_t scalar = 0;
    litryn_typesetting_reader reader =
        litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_SCALARS);
    for (size_t i = 0; i < b->breaks.opportunity_count; ++i)
    {
        candidate_at(b, i, &scalar, &reader);
    }
    return LITRYN_OK;
}

/* Measures the positions of every candidate of the paragraphs holding candidates first to last. */
static litryn_result position(builder *b, size_t first, size_t last)
{
    if (first > last || last >= b->breaks.opportunity_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    candidate *c = b->candidates.data;
    const size_t through = opportunity(b, last).paragraph;
    for (size_t p = opportunity(b, first).paragraph; p <= through; ++p)
    {
        const litryn_linebreak_paragraph q_value = litryn_linebreak_paragraph_at(&b->breaks, p);
        const litryn_linebreak_paragraph *q = &q_value;
        TRY(prepare(b, p));
        if (!q->opportunity_count || c[q->first_opportunity].positioned)
        {
            continue;
        }
        for (size_t i = q->first_opportunity; i < q->first_opportunity + q->opportunity_count; ++i)
        {
            const litryn_linebreak_opportunity o =
                litryn_linebreak_paragraph_opportunity(q, i - q->first_opportunity);
            TRY(point_at(b, o.separator_length ? o.separator_start : o.logical_boundary,
                         &c[i].position));
        }
        c[q->first_opportunity].positioned = true;
    }
    return LITRYN_OK;
}

litryn_result litryn_flow_segment(litryn_flow_engine *b, size_t first, size_t last)
{
    TRY(position(b, first, last));
    litryn_vector_clear(&b->prefix_index.entries);
    litryn_vector_clear(&b->distance_index.entries);
    candidate *c = b->candidates.data;
    size_t safe = LITRYN_LINEFLOW_NONE;
    size_t deferred = LITRYN_LINEFLOW_NONE;
    const size_t paragraph = opportunity(b, first).paragraph;
    for (size_t i = last + 1; i > first;)
    {
        --i;
        if (c[i].deferred)
        {
            deferred = i;
        }
        else
        {
            safe = i;
        }
        c[i].next_safe = safe;
        c[i].next_deferred = deferred;
        if (!c[i].deferred && c[i].position.aligned && c[i].position.run != LITRYN_LINEFLOW_NONE)
        {
            entry e = {.group = c[i].position.run,
                       .candidate = i,
                       .key = signed_key(c[i].position.prefix)};
            TRY(litryn_vector_append(&b->prefix_index.entries, &e, 1));
            e.group = 0;
            if (!distance_in(b, c[i].position, paragraph, &e.key))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(litryn_vector_append(&b->distance_index.entries, &e, 1));
        }
    }
    TRY(index_build(b, &b->prefix_index));
    return index_build(b, &b->distance_index);
}

static size_t scalar_lower(const builder *b, const litryn_typesetting_paragraph *p, size_t byte)
{
    size_t low = 0;
    size_t high = p->scalar_count;
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        if (litryn_typesetting_scalar_at(&b->text, p->first_scalar + mid).logical_start < byte)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

static size_t scalar_byte(const builder *b, const litryn_typesetting_paragraph *p, size_t index)
{
    return index == p->scalar_count
               ? p->logical_start + p->logical_length
               : litryn_typesetting_scalar_at(&b->text, p->first_scalar + index).logical_start;
}

size_t litryn_flow_cluster_lower(const litryn_flow_engine *b, size_t byte)
{
    return cluster_lower(b, byte);
}

bool litryn_flow_cluster_boundary(const litryn_flow_engine *b, size_t byte)
{
    size_t i;
    return litryn_flow_cluster_find(b, byte, &i);
}

bool litryn_flow_cluster_find(const litryn_flow_engine *b, size_t byte, size_t *index)
{
    const size_t i = cluster_lower(b, byte);
    *index = i;
    return i == 0 || litryn_typesetting_cluster_at(&b->text, i - 1).logical_start +
                             litryn_typesetting_cluster_at(&b->text, i - 1).logical_length <=
                         byte;
}

litryn_result litryn_flow_measure_range(const litryn_flow_engine *b, size_t start, size_t end,
                                        litryn_layout_unit *out)
{
    size_t first = 0;
    size_t last = 0;
    if (!b || !out || start > end || !litryn_flow_cluster_find(b, start, &first) ||
        !litryn_flow_cluster_find(b, end, &last))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_flow_measure_found(b, start, first, end, last, out);
}

litryn_result litryn_flow_measure_found(const litryn_flow_engine *b, size_t start, size_t first,
                                        size_t end, size_t last, litryn_layout_unit *out)
{
    if (!b || !out || start > end || !found(b, start, first) || !found(b, end, last))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (start == end)
    {
        *out = 0;
        return LITRYN_OK;
    }
    point a;
    point z;
    TRY(point_from(b, start, first, &a));
    TRY(point_from(b, end, last, &z));
    return width_between(b, a, z, out);
}

/* An edge that joins the original run `run`: its glyphs and the run's slice are one group. */
static bool joins(const builder *b, const litryn_flow_join *edge, size_t run)
{
    if (!edge || edge->run != run || run >= b->text.run_count)
    {
        return false;
    }
    const litryn_typesetting_run *record = litryn_typesetting_run_at(&b->text, run).record;
    return !record->object && !record->tab_space && !record->drop_cap;
}

/* One original run's slice of `design` units, with the joined edges' glyphs, less their widths. */
static litryn_result slice_joined(const builder *b, size_t run, int64_t design,
                                  const litryn_flow_join *before, const litryn_flow_join *after,
                                  litryn_layout_unit *out)
{
    const run_measure *m = &((const run_measure *)b->runs.data)[run];
    litryn_layout_unit counted = 0;
    if (joins(b, before, run))
    {
        TRY(add_signed(design, before->design, &design));
        counted = before->width;
    }
    if (joins(b, after, run))
    {
        TRY(add_signed(design, after->design, &design));
        TRY(add_signed(counted, after->width, &counted));
    }
    litryn_layout_unit width;
    const litryn_typesetting_run_view source = litryn_typesetting_run_at(&b->text, run);
    TRY(magnitude(design, m, &source, &width));
    return difference(width, counted, out);
}

/* litryn_flow_measure_joined between two aligned points. */
static litryn_result joined_between(const builder *b, point a, point z,
                                    const litryn_flow_join *before, const litryn_flow_join *after,
                                    litryn_layout_unit *out)
{
    if (!a.aligned || !z.aligned)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (a.run == LITRYN_LINEFLOW_NONE)
    {
        *out = 0;
        return LITRYN_OK;
    }
    const run_measure *ma = &((const run_measure *)b->runs.data)[a.run];
    int64_t delta;
    if (a.run == z.run)
    {
        TRY(difference(z.prefix, a.prefix, &delta));
        return slice_joined(b, a.run, delta, before, after, out);
    }
    /* The first run's slice, the whole runs between, the last run's slice. */
    litryn_u64 z_before;
    if (z.run == LITRYN_LINEFLOW_NONE ||
        !run_before_in(b, z.run, litryn_typesetting_run_at(&b->text, a.run).paragraph, &z_before))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit head;
    litryn_layout_unit tail;
    TRY(difference(ma->total, a.prefix, &delta));
    TRY(slice_joined(b, a.run, delta, before, NULL, &head));
    TRY(slice_joined(b, z.run, z.prefix, NULL, after, &tail));
    if (z_before < ma->after || z_before - ma->after > (litryn_u64)INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(add_signed(head, (int64_t)(z_before - ma->after), &head));
    return add_signed(head, tail, out);
}

litryn_result litryn_flow_measure_joined(const litryn_flow_engine *b, size_t start, size_t first,
                                         size_t end, size_t last, const litryn_flow_join *before,
                                         const litryn_flow_join *after, litryn_layout_unit *out)
{
    const bool any = (before && before->run != SIZE_MAX) || (after && after->run != SIZE_MAX);
    if (!any)
    {
        return litryn_flow_measure_found(b, start, first, end, last, out);
    }
    if (!b || !out || start > end || !found(b, start, first) || !found(b, end, last))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (start == end)
    {
        /* Two patches meeting: one group where both edges join one run. */
        *out = 0;
        if (before && after && before->run == after->run && joins(b, before, before->run))
        {
            /* No original text between them: no point has read the run's measure yet. */
            TRY(prepare(b, litryn_typesetting_run_at(&b->text, before->run).paragraph));
            return slice_joined(b, before->run, 0, before, after, out);
        }
        return LITRYN_OK;
    }
    point a;
    point z;
    TRY(point_from(b, start, first, &a));
    TRY(point_from(b, end, last, &z));
    return joined_between(b, a, z, before, after, out);
}

litryn_result litryn_flow_width_joined(const litryn_flow_engine *b, size_t start, size_t end,
                                       const litryn_flow_join *before,
                                       const litryn_flow_join *after, litryn_layout_unit *out)
{
    size_t first = 0;
    size_t last = 0;
    if (!b || !out || start > end || !litryn_flow_cluster_find(b, start, &first) ||
        !litryn_flow_cluster_find(b, end, &last))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_flow_measure_joined(b, start, first, end, last, before, after, out);
}

/* Whether a tab stands between two boundaries (LANGUAGE §4). */
static bool tab_between(const builder *b, size_t from, size_t to)
{
    for (size_t i = cluster_lower(b, from);
         i < b->text.cluster_count && litryn_typesetting_cluster_at(&b->text, i).logical_start < to;
         ++i)
    {
        if (litryn_typesetting_cluster_at(&b->text, i).flags & LITRYN_TYPESETTING_CLUSTER_TAB)
        {
            return true;
        }
    }
    return false;
}

/* Whether a cluster takes fixed letter spacing where its line goes on after it, as composition
 * tells (litryn_fixed_tracking_line): not a word space, a tab or a drop cap, not ending inside a
 * grapheme cluster, and some glyph advance in its unit (it and the JOINED clusters of its run
 * before it). Shaped text is original, so its logical bytes are the ones composition displays. */
static bool tracked_cluster(const builder *b, const litryn_text_itemization_view *items,
                            litryn_text_cursor *text, size_t i)
{
    const litryn_typesetting_cluster c_value = litryn_typesetting_cluster_at(&b->text, i);
    const litryn_typesetting_cluster *c = &c_value;
    const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, c->run);
    const litryn_typesetting_run_view *r = &r_at;
    if ((c->flags & (LITRYN_TYPESETTING_CLUSTER_TAB | LITRYN_TYPESETTING_CLUSTER_JOINED)) ||
        r->record->drop_cap ||
        (c->logical_length == 1 && litryn_text_byte_at(items, text, c->logical_start) == 0x20))
    {
        return false;
    }
    int64_t sum = 0;
    for (size_t k = i + 1; k-- > r->first_cluster;)
    {
        const litryn_typesetting_cluster u_value = litryn_typesetting_cluster_at(&b->text, k);
        const litryn_typesetting_cluster *u = &u_value;
        if (k < i && !(u->flags & LITRYN_TYPESETTING_CLUSTER_JOINED))
        {
            break;
        }
        for (size_t g = u->first_glyph; g < u->first_glyph + u->glyph_count; ++g)
        {
            sum += litryn_typesetting_glyph_at(&b->text, g).x_advance;
        }
    }
    return sum != 0;
}

/* The clusters of paragraph q: [*first, *past). */
static void paragraph_clusters(const builder *b, const litryn_typesetting_paragraph *q,
                               size_t *first, size_t *past)
{
    *first = *past = 0;
    if (q->run_count)
    {
        const litryn_typesetting_run_view last =
            litryn_typesetting_run_at(&b->text, q->first_run + q->run_count - 1);
        *first = litryn_typesetting_run_at(&b->text, q->first_run).first_cluster;
        *past = last.first_cluster + last.record->cluster_count;
    }
}

/* The paragraph of a cluster. */
static litryn_typesetting_paragraph paragraph_of(const builder *b, size_t cluster)
{
    const size_t run = litryn_typesetting_cluster_at(&b->text, cluster).run;
    return litryn_typesetting_paragraph_at(&b->text,
                                           litryn_typesetting_run_at(&b->text, run).paragraph);
}

static bool tracking_asks(const litryn_typesetting_run *r)
{
    return r->key.tracking.numerator && !r->drop_cap;
}

/* Paragraph q's fixed letter spacing (builder.tracking). */
static litryn_result tracking_make(builder *b, const litryn_typesetting_paragraph *q)
{
    b->tracking.first = b->tracking.past = 0; /* No paragraph's until it is whole. */
    b->tracking.floor = 0;
    b->tracking.negative = false;
    litryn_vector_clear(&b->tracking.points);
    bool any = false;
    for (size_t i = q->first_run; i < q->first_run + q->run_count; ++i)
    {
        const litryn_typesetting_run *r = litryn_typesetting_run_at(&b->text, i).record;
        any |= tracking_asks(r);
        b->tracking.negative |= tracking_asks(r) && r->key.tracking.negative;
    }
    size_t first;
    size_t past;
    paragraph_clusters(b, q, &first, &past);
    litryn_text_itemization_view items;
    litryn_text_cursor text = {0};
    tracking_point at = {0};
    if (any)
    {
        TRY(litryn_text_itemization_get(b->text.itemization, &items));
        TRY(litryn_vector_reserve(&b->tracking.points, past - first + 1));
        TRY(litryn_vector_append(&b->tracking.points, &at, 1));
    }
    for (size_t i = q->first_run; any && i < q->first_run + q->run_count; ++i)
    {
        const litryn_typesetting_run_view r = litryn_typesetting_run_at(&b->text, i);
        litryn_layout_unit amount = 0;
        if (tracking_asks(r.record))
        {
            TRY(litryn_fixed_tracking_amount(&r.record->key, &amount));
        }
        for (size_t c = r.first_cluster; c < r.first_cluster + r.record->cluster_count; ++c)
        {
            if (tracked_cluster(b, &items, &text, c))
            {
                b->tracking.floor = amount < b->tracking.floor ? amount : b->tracking.floor;
                TRY(add_signed(at.sum, amount, &at.sum));
                at.last = c + 1;
            }
            at.asked += tracking_asks(r.record);
            TRY(litryn_vector_append(&b->tracking.points, &at, 1));
        }
    }
    b->work.spaced_clusters += any ? past - first : 0;
    b->tracking.first = first;
    b->tracking.past = past;
    return LITRYN_OK;
}

/* The fixed letter spacing before clusters [first, last) of one paragraph and past them:
 * (*out)[i] before cluster first + i. NULL for no clusters, and where no run of the paragraph asks
 * for any. The points are a cache of the immutable shaping, as the measures are (prepare). */
static litryn_result tracking_of(const builder *engine, size_t first, size_t last,
                                 const tracking_point **out)
{
    builder *b = (builder *)engine;
    *out = NULL;
    if (first >= last)
    {
        return LITRYN_OK;
    }
    if (last > b->text.cluster_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (first < b->tracking.first || first >= b->tracking.past)
    {
        const litryn_typesetting_paragraph q = paragraph_of(b, first);
        TRY(tracking_make(b, &q));
    }
    if (last > b->tracking.past)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->tracking.points.length)
    {
        *out = (const tracking_point *)b->tracking.points.data + (first - b->tracking.first);
    }
    return LITRYN_OK;
}

/* The fixed letter spacing (LANGUAGE §6) of the clusters from one boundary to another, added to
 * *out; the line's last tracked cluster, `last` (tracking_last), takes none. */
static litryn_result tracking_add(const builder *b, size_t from, size_t to, size_t last,
                                  litryn_layout_unit *out)
{
    const size_t first = from < to ? cluster_lower(b, from) : 0;
    const size_t end = from < to ? cluster_lower(b, to) : 0;
    const tracking_point *t;
    TRY(tracking_of(b, first, end, &t));
    if (!t)
    {
        return LITRYN_OK;
    }
    int64_t sum = t[end - first].sum - t[0].sum;
    if (last != SIZE_MAX && last >= first && last < end)
    {
        sum -= t[last - first + 1].sum - t[last - first].sum;
    }
    return add_signed(*out, sum, out);
}

/* The index's width of [from, to), without tracking. */
static litryn_result interval_width(const builder *b, size_t from, size_t to,
                                    litryn_layout_unit *out)
{
    *out = 0;
    if (from >= to)
    {
        return LITRYN_OK;
    }
    point a;
    point z;
    TRY(point_at(b, from, &a));
    TRY(point_at(b, to, &z));
    return width_between(b, a, z, out);
}

/* The index's width of [from, to) and its tracking (tracking_add), added. */
static litryn_result interval_add(const builder *b, size_t from, size_t to, size_t last,
                                  litryn_layout_unit *out)
{
    litryn_layout_unit width;
    TRY(interval_width(b, from, to, &width));
    TRY(tracking_add(b, from, to, last, &width));
    return add_signed(*out, width, out);
}

/* Run r's part of [segment, end). */
static size_t part_start(const litryn_typesetting_run_view *r, size_t segment)
{
    return r->logical_start > segment ? r->logical_start : segment;
}

static size_t part_end(const litryn_typesetting_run_view *r, size_t end)
{
    return r->logical_start + r->record->logical_length < end
               ? r->logical_start + r->record->logical_length
               : end;
}

/* A decimal stop's text, [segment, end) after its tab from cluster `from`: its width between the
 * tab and its first full stop on the page, added, as the composed line's decimal_prefix measures
 * it. Its runs show in UAX #9 L2's order, the tab at the paragraph's level `base`: one stands on
 * the tab's side of the full stop's run exactly when the lowest level from one to the other has
 * base's parity (for a run logically before it) or not (after it). Within the full stop's run, the
 * tab's side holds its logically earlier clusters when its direction is the paragraph's, else its
 * later ones; from a right edge, the part's width less that of the rest, as glyph geometry rounds
 * from its left. The whole text when it holds no full stop. */
static litryn_result decimal_width(const builder *b, size_t from, size_t segment, size_t end,
                                   unsigned char base, size_t last, litryn_layout_unit *out)
{
    size_t k = from;
    while (k < b->text.cluster_count &&
           litryn_typesetting_cluster_at(&b->text, k).logical_start < end &&
           !(litryn_typesetting_cluster_at(&b->text, k).flags & LITRYN_TYPESETTING_CLUSTER_DECIMAL))
    {
        ++k;
    }
    if (k == b->text.cluster_count ||
        litryn_typesetting_cluster_at(&b->text, k).logical_start >= end)
    {
        return interval_add(b, segment, end, last, out);
    }
    const litryn_typesetting_cluster c_value = litryn_typesetting_cluster_at(&b->text, k);
    const litryn_typesetting_cluster *c = &c_value;
    const size_t held = c->run;
    const litryn_typesetting_run_view owner = litryn_typesetting_run_at(&b->text, held);
    unsigned char low = owner.record->level;
    for (size_t j = held; j-- > 0;)
    {
        const litryn_typesetting_run_view current = litryn_typesetting_run_at(&b->text, j);
        if (current.logical_start + current.record->logical_length <= segment)
        {
            break;
        }
        low = current.record->level < low ? current.record->level : low;
        if (((low ^ base) & 1u) == 0)
        {
            TRY(interval_add(b, part_start(&current, segment), part_end(&current, end), last, out));
        }
    }
    low = owner.record->level;
    for (size_t j = held + 1; j < b->text.run_count; ++j)
    {
        const litryn_typesetting_run_view current = litryn_typesetting_run_at(&b->text, j);
        if (current.logical_start >= end)
        {
            break;
        }
        low = current.record->level < low ? current.record->level : low;
        if ((low ^ base) & 1u)
        {
            TRY(interval_add(b, part_start(&current, segment), part_end(&current, end), last, out));
        }
    }
    const size_t start = part_start(&owner, segment);
    const size_t stop = part_end(&owner, end);
    const size_t after = c->logical_start + c->logical_length;
    const bool earlier = ((owner.record->level ^ base) & 1u) == 0;
    const size_t side_from = earlier ? start : after;
    const size_t side_to = earlier ? c->logical_start : stop;
    if (!(base & 1u))
    {
        return interval_add(b, side_from, side_to, last, out);
    }
    /* The rest, from the part's left through the full stop: its later clusters with it when
     * earlier, else its earlier ones. */
    litryn_layout_unit all;
    litryn_layout_unit rest;
    TRY(interval_width(b, start, stop, &all));
    TRY(interval_width(b, earlier ? c->logical_start : start, earlier ? stop : after, &rest));
    if (rest > all)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_layout_unit side = all - rest;
    TRY(tracking_add(b, side_from, side_to, last, &side));
    return add_signed(*out, side, out);
}

/* The last tracked one of clusters [first, last); SIZE_MAX for none, and where none asks for any.
 */
static litryn_result tracking_last(const builder *b, size_t first, size_t last, size_t *out)
{
    const tracking_point *t;
    TRY(tracking_of(b, first, last, &t));
    *out = t && t[last - first].last > first ? t[last - first].last - 1 : SIZE_MAX;
    return LITRYN_OK;
}

/* A line's width from a boundary to another, its pen starting at prefix, each tab advancing to
 * the next stop (every four spaces of its own font and size) as the composed line's fold does:
 * the index's widths between tabs, which count no tab, and the fixed letter spacing they lack. */
static litryn_result tabbed_width(const builder *b, size_t from, size_t to,
                                  litryn_layout_unit prefix, const litryn_flow_join *before,
                                  litryn_layout_unit *out)
{
    size_t last;
    TRY(tracking_last(b, cluster_lower(b, from), cluster_lower(b, to), &last));
    litryn_layout_unit pen = prefix;
    size_t segment = from;
    for (size_t i = cluster_lower(b, from);
         i < b->text.cluster_count && litryn_typesetting_cluster_at(&b->text, i).logical_start < to;
         ++i)
    {
        const litryn_typesetting_cluster c_value = litryn_typesetting_cluster_at(&b->text, i);
        const litryn_typesetting_cluster *c = &c_value;
        if (!(c->flags & LITRYN_TYPESETTING_CLUSTER_TAB))
        {
            continue;
        }
        litryn_layout_unit width = 0;
        /* The first segment's run slice is measured with the patch glyphs before it. */
        TRY(litryn_flow_width_joined(b, segment, c->logical_start, segment == from ? before : NULL,
                                     NULL, &width));
        TRY(tracking_add(b, segment, c->logical_start, last, &width));
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, c->run);
        const litryn_typesetting_run_view *r = &r_at;
        litryn_layout_unit size;
        litryn_layout_unit space;
        TRY(litryn_layout_from_length(r->record->key.size, &size));
        TRY(litryn_layout_scale_advance(r->record->tab_space, size, r->record->units_per_em,
                                        &space));
        if (width > INT64_MAX - pen)
        {
            return LITRYN_ERROR_LIMIT;
        }
        pen += width;
        segment = c->logical_start + c->logical_length;
        /* Ending the line, it takes none. */
        if (segment < to)
        {
            litryn_layout_unit stop;
            unsigned align;
            size_t index;
            litryn_tab_stops stops;
            if (!litryn_tab_table_stops(b->text.tab_lists, r->record->tab_stops, &stops) ||
                !litryn_tab_stop_next(&stops, space, b->measure, pen, &stop, &align, &index))
            {
                return LITRYN_ERROR_LIMIT;
            }
            /* The text after it, to the next tab or the line's end, for an end or centre stop;
             * to its first full stop on the page for a decimal one. */
            litryn_layout_unit following = 0;
            if (align != LITRYN_TAB_ALIGN_START)
            {
                size_t next = to;
                for (size_t k = i + 1;
                     k < b->text.cluster_count &&
                     litryn_typesetting_cluster_at(&b->text, k).logical_start < to;
                     ++k)
                {
                    if (litryn_typesetting_cluster_at(&b->text, k).flags &
                        LITRYN_TYPESETTING_CLUSTER_TAB)
                    {
                        next = litryn_typesetting_cluster_at(&b->text, k).logical_start;
                        break;
                    }
                }
                if (align == LITRYN_TAB_ALIGN_DECIMAL)
                {
                    TRY(decimal_width(
                        b, i + 1, segment, next,
                        litryn_typesetting_paragraph_at(&b->text, r->paragraph).base_level, last,
                        &following));
                }
                else
                {
                    TRY(interval_add(b, segment, next, last, &following));
                }
            }
            pen += litryn_tab_advance(pen, stop, align, following);
        }
    }
    litryn_layout_unit rest = 0;
    if (segment < to || segment == from)
    {
        TRY(litryn_flow_width_joined(b, segment, to, segment == from ? before : NULL, NULL, &rest));
    }
    TRY(tracking_add(b, segment, to, last, &rest));
    if (rest > INT64_MAX - pen)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = pen + rest;
    return LITRYN_OK;
}

litryn_result litryn_flow_select(litryn_flow_engine *b, size_t paragraph, size_t start,
                                 size_t first, size_t last, size_t prefix_end,
                                 litryn_layout_unit prefix_width, const litryn_flow_join *before,
                                 litryn_flow_selection *out)
{
    *out = (litryn_flow_selection){0};
    TRY(position(b, first, last));
    const candidate *c = b->candidates.data;
    const litryn_linebreak_opportunity terminal_value = opportunity(b, last);
    const litryn_linebreak_opportunity *terminal = &terminal_value;
    size_t finish =
        terminal->separator_length ? terminal->separator_start : terminal->logical_boundary;
    if (prefix_end < start || prefix_end > finish || prefix_width < 0 || first > last)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!c[last].position.aligned)
    {
        out->outcome = LITRYN_LINEFLOW_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY;
        out->boundary = finish;
        return LITRYN_OK;
    }
    point begin;
    TRY(point_at(b, prefix_end, &begin));
    if (!begin.aligned)
    {
        out->outcome = LITRYN_LINEFLOW_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY;
        out->boundary = prefix_end;
        return LITRYN_OK;
    }
    size_t chosen = LITRYN_LINEFLOW_NONE;
    litryn_layout_unit width = 0;
    /* A tab's advance depends on its pen, so widths with one are not differences of the index:
     * each candidate is measured whole, the last that fits taken. So is a width with fixed letter
     * spacing (LANGUAGE §6), which the index lacks, and which its line's last cluster lacks. */
    const size_t from = cluster_lower(b, prefix_end);
    const size_t to = cluster_lower(b, finish);
    const tracking_point *tracking;
    TRY(tracking_of(b, from, to, &tracking));
    const bool tabs = tab_between(b, prefix_end, finish) ||
                      (tracking && tracking[to - from].asked != tracking[0].asked);
    for (size_t k = last + 1; tabs && k-- > first;)
    {
        const litryn_linebreak_opportunity o_value = opportunity(b, k);
        const litryn_linebreak_opportunity *o = &o_value;
        const size_t at = o->separator_length ? o->separator_start : o->logical_boundary;
        if (c[k].deferred || !c[k].position.aligned || at < prefix_end)
        {
            continue;
        }
        TRY(tabbed_width(b, prefix_end, at, prefix_width, before, &width));
        if (width <= b->measure)
        {
            chosen = k;
            break;
        }
    }
    if (!tabs && !c[last].deferred)
    {
        if (prefix_end != finish)
        {
            TRY(joined_between(b, begin, c[last].position, before, NULL, &width));
        }
        if (width > INT64_MAX - prefix_width)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (width + prefix_width <= b->measure)
        {
            chosen = last;
        }
    }
    if (!tabs && chosen == LITRYN_LINEFLOW_NONE && prefix_width <= b->measure)
    {
        chosen = fitting(b, begin, first, b->measure - prefix_width, before);
    }
    if (chosen == LITRYN_LINEFLOW_NONE)
    {
        size_t deferred = c[first].next_deferred;
        if (deferred != LITRYN_LINEFLOW_NONE)
        {
            out->outcome = LITRYN_LINEFLOW_RESHAPE_REQUIRED;
            out->opportunity = deferred;
            out->boundary = opportunity(b, deferred).logical_boundary;
            out->reason = c[deferred].reason;
            return LITRYN_OK;
        }
        chosen = c[first].next_safe;
        if (chosen == LITRYN_LINEFLOW_NONE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_linebreak_opportunity o_value = opportunity(b, chosen);
    const litryn_linebreak_opportunity *o = &o_value;
    size_t end = o->separator_length ? o->separator_start : o->logical_boundary;
    if (!c[chosen].position.aligned)
    {
        out->outcome = LITRYN_LINEFLOW_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY;
        out->boundary = end;
        return LITRYN_OK;
    }
    width = 0;
    if (tabs)
    {
        TRY(tabbed_width(b, prefix_end, end, prefix_width, before, &width));
    }
    else
    {
        if (prefix_end != end)
        {
            TRY(joined_between(b, begin, c[chosen].position, before, NULL, &width));
        }
        if (width > INT64_MAX - prefix_width)
        {
            return LITRYN_ERROR_LIMIT;
        }
        width += prefix_width;
    }
    out->opportunity = chosen;
    out->boundary = o->logical_boundary;
    out->line =
        (litryn_lineflow_line){.paragraph = paragraph,
                               .logical_start = start,
                               .logical_length = end - start,
                               .consumed_boundary = o->logical_boundary,
                               .end = o->hard_break      ? LITRYN_LINEFLOW_HARD_BREAK
                                      : o->uax_mandatory ? LITRYN_LINEFLOW_UNICODE_FORCED_BREAK
                                      : o->terminal      ? LITRYN_LINEFLOW_PARAGRAPH_END
                                                         : LITRYN_LINEFLOW_SOFT_WRAP,
                               .natural_advance = width,
                               .max_inline_advance = b->measure,
                               .overfull = width > b->measure};
    return LITRYN_OK;
}

static litryn_result bidi_prepare(builder *b, size_t paragraph)
{
    if (b->bidi != NULL && b->bidi_paragraph == paragraph)
    {
        return LITRYN_OK;
    }
    if (b->bidi)
    {
        SBParagraphRelease(b->bidi);
    }
    if (b->algorithm)
    {
        SBAlgorithmRelease(b->algorithm);
    }
    b->bidi = NULL;
    b->algorithm = NULL;
    const litryn_typesetting_paragraph p_shaped =
        litryn_typesetting_paragraph_at(&b->text, paragraph);
    const litryn_typesetting_paragraph *p = &p_shaped;
    /* Preserve the typesetting dependency cap; reconstruct only its scalar table. */
    if (p->scalar_count > UINT32_MAX || p->scalar_count > (SIZE_MAX - 65536) / 256)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_reserve(&b->scratch, p->scalar_count));
    SBUInt32 *text = b->scratch.data;
    for (size_t i = 0; i < p->scalar_count; ++i)
    {
        const litryn_typesetting_scalar s_value =
            litryn_typesetting_scalar_at(&b->text, p->first_scalar + i);
        const litryn_typesetting_scalar *s = &s_value;
        text[i] = s->kind == LITRYN_TEXT_ITEM_HARD_BREAK ? 0x2028 : s->value;
    }
    if (p->scalar_count > b->work.peak_scalar_scratch)
    {
        b->work.peak_scalar_scratch = p->scalar_count;
    }
    SBCodepointSequence sequence = {.stringEncoding = SBStringEncodingUTF32,
                                    .stringBuffer = text,
                                    .stringLength = p->scalar_count};
    SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
    if (algorithm == NULL)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    SBParagraphRef bidi = SBAlgorithmCreateParagraph(algorithm, 0, p->scalar_count, p->base_level);
    if (bidi == NULL)
    {
        SBAlgorithmRelease(algorithm);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    litryn_result status = LITRYN_OK;
    if (SBParagraphGetOffset(bidi) != 0 || SBParagraphGetLength(bidi) != p->scalar_count ||
        SBParagraphGetBaseLevel(bidi) != p->base_level)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const SBLevel *levels = SBParagraphGetLevelsPtr(bidi);
    for (size_t i = 0; status == LITRYN_OK && i < p->scalar_count; ++i)
    {
        if (levels[i] != litryn_typesetting_scalar_at(&b->text, p->first_scalar + i).level)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    ++b->work.bidi_paragraphs;

    if (status != LITRYN_OK)
    {
        SBParagraphRelease(bidi);
        SBAlgorithmRelease(algorithm);
        return status;
    }
    b->bidi = bidi;
    b->algorithm = algorithm;
    b->bidi_paragraph = paragraph;
    return LITRYN_OK;
}

/* A left-to-right paragraph whose scalars all precede U+0590 has no right-to-left, Arabic number
 * or explicit embedding, override or isolate character, so the bidi algorithm resolves every
 * scalar to level 0 and each of its lines is one level-0 run: no analysis needed. Lines come
 * paragraph by paragraph, so the last answer is kept. */
static bool plain_ltr(builder *b, size_t paragraph)
{
    if (b->plain_paragraph != paragraph + 1)
    {
        const litryn_typesetting_paragraph p_shaped =
            litryn_typesetting_paragraph_at(&b->text, paragraph);
        const litryn_typesetting_paragraph *p = &p_shaped;
        bool plain = p->base_level == 0;
        for (size_t i = 0; plain && i < p->scalar_count; ++i)
        {
            const litryn_typesetting_scalar s_value =
                litryn_typesetting_scalar_at(&b->text, p->first_scalar + i);
            const litryn_typesetting_scalar *s = &s_value;
            plain = s->kind == LITRYN_TEXT_ITEM_HARD_BREAK || s->kind == LITRYN_TEXT_ITEM_OBJECT ||
                    s->value < 0x0590;
        }
        b->plain = plain;
        b->plain_paragraph = paragraph + 1;
    }
    return b->plain;
}

/* Appends the visual bidi runs of one logical line. The paragraph's checked analysis is cached;
 * callers associate their own clusters separately. */
litryn_result litryn_flow_bidi(litryn_flow_engine *b, size_t paragraph, size_t line, size_t byte,
                               size_t length, litryn_vector *out)
{
    if (length == 0)
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_paragraph p_shaped =
        litryn_typesetting_paragraph_at(&b->text, paragraph);
    const litryn_typesetting_paragraph *p = &p_shaped;
    size_t start = scalar_lower(b, p, byte);
    size_t end = scalar_lower(b, p, byte + length);
    if (start >= end || scalar_byte(b, p, start) != byte || scalar_byte(b, p, end) != byte + length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (plain_ltr(b, paragraph))
    {
        ++b->work.bidi_lines;
        ++b->work.bidi_runs;
        const litryn_lineflow_bidi_run r = {.line = line,
                                            .logical_start = byte,
                                            .logical_length = length,
                                            .level = 0,
                                            .direction = LITRYN_TYPESETTING_LTR};
        return litryn_vector_append(out, &r, 1);
    }
    TRY(bidi_prepare(b, paragraph));
    SBLineRef visual = SBParagraphCreateLine(b->bidi, start, end - start);
    if (!visual)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    ++b->work.bidi_lines;
    litryn_result status = LITRYN_OK;
    const SBRun *runs = SBLineGetRunsPtr(visual);
    size_t coverage = 0;
    for (size_t i = 0; i < SBLineGetRunCount(visual) && status == LITRYN_OK; ++i)
    {
        size_t begin = runs[i].offset;
        size_t finish = begin + runs[i].length;
        if (begin < start || begin >= end || finish > end || finish <= begin)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        coverage += finish - begin;
        litryn_lineflow_bidi_run r = {
            .line = line,
            .logical_start = scalar_byte(b, p, begin),
            .logical_length = scalar_byte(b, p, finish) - scalar_byte(b, p, begin),
            .level = runs[i].level,
            .direction = (runs[i].level & 1U) ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR};
        status = litryn_vector_append(out, &r, 1);
        ++b->work.bidi_runs;
    }
    SBLineRelease(visual);
    if (status == LITRYN_OK && coverage != end - start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return status;
}

litryn_lineflow_work litryn_flow_work(const litryn_flow_engine *b)
{
    return b->work;
}

void litryn_flow_destroy(litryn_flow_engine *b)
{
    if (!b)
    {
        return;
    }

    if (b->bidi)
    {
        SBParagraphRelease(b->bidi);
    }
    if (b->algorithm)
    {
        SBAlgorithmRelease(b->algorithm);
    }
    litryn_vector *v[] = {&b->runs,
                          &b->clusters,
                          &b->candidates,
                          &b->scratch,
                          &b->radix_scratch,
                          &b->prefix_index.entries,
                          &b->prefix_index.maxima,
                          &b->distance_index.entries,
                          &b->distance_index.maxima,
                          &b->boundary_buckets,
                          &b->tracking.points,
                          &b->desired.points,
                          &b->desired.runs,
                          &b->prepared};
    for (size_t i = 0; i < 14; ++i)
    {
        litryn_vector_destroy(v[i]);
    }
    litryn_deallocate(b->allocator, b, sizeof(*b), _Alignof(litryn_flow_engine));
}

bool litryn_flow_serves(const litryn_flow_engine *b, const litryn_linebreak_result *input,
                        litryn_layout_unit measure)
{
    litryn_linebreak_view v;
    return b && input && b->measure == measure && litryn_linebreak_get(input, &v) == LITRYN_OK &&
           v.typesetting == b->breaks.typesetting && v.paragraphs == b->breaks.paragraphs &&
           v.opportunity_count == b->breaks.opportunity_count;
}

litryn_result litryn_flow_tracking_span(const litryn_flow_engine *b, size_t first, size_t last,
                                        litryn_fixed_tracking_span *out)
{
    *out = (litryn_fixed_tracking_span){0};
    const tracking_point *t;
    TRY(tracking_of(b, first, last, &t));
    if (!t)
    {
        return LITRYN_OK;
    }
    out->sum = t[last - first].sum - t[0].sum;
    size_t at;
    TRY(tracking_last(b, first, last, &at));
    if (at != SIZE_MAX)
    {
        out->last = t[at - first + 1].sum - t[at - first].sum;
        out->any = true;
    }
    return LITRYN_OK;
}

/* A shaped cluster's desired letter spacing class (litryn_desired_letter_eligible); its run's
 * amount is the request's. Shaped text is original, so its logical bytes are the displayed ones. */
static litryn_result desired_class(const builder *b, const litryn_text_itemization_view *items,
                                   litryn_text_cursor *text, size_t i, litryn_layout_unit letter,
                                   litryn_desired_class *out)
{
    const litryn_typesetting_cluster c_value = litryn_typesetting_cluster_at(&b->text, i);
    const litryn_typesetting_cluster *c = &c_value;
    const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, c->run);
    const litryn_typesetting_run_view *r = &r_at;
    *out = (litryn_desired_class){0};
    if (!letter || (c->flags & LITRYN_TYPESETTING_CLUSTER_TAB))
    {
        return LITRYN_OK;
    }
    int64_t design = 0;
    for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
    {
        design += litryn_typesetting_glyph_at(&b->text, g).x_advance;
    }
    bool eligible = false;
    TRY(litryn_desired_letter_eligible(
        &r->record->key, r->record->units_per_em, design,
        c->logical_length &&
            !(c->logical_length == 1 && litryn_text_byte_at(items, text, c->logical_start) == 0x20),
        true, &eligible));
    if (eligible)
    {
        *out = (litryn_desired_class){.face = r->record->face,
                                      .units_per_em = r->record->units_per_em,
                                      .size = r->record->key.size,
                                      .letter = letter};
    }
    return LITRYN_OK;
}

void litryn_flow_desired_from(litryn_flow_engine *b, litryn_desired_fn fn, void *user)
{
    b->desired.fn = fn;
    b->desired.user = user;
    b->desired.first = b->desired.past = 0;
}

/* The desired spacing of each run of paragraph q; *any: one has some. */
static litryn_result desired_ask(builder *b, const litryn_typesetting_paragraph *q, bool *any)
{
    *any = false;
    b->desired.first_run = q->first_run;
    b->desired.negative = false;
    litryn_vector_clear(&b->desired.runs);
    TRY(litryn_vector_reserve(&b->desired.runs, q->run_count));
    for (size_t i = q->first_run; i < q->first_run + q->run_count; ++i)
    {
        const litryn_typesetting_run_view r = litryn_typesetting_run_at(&b->text, i);
        const litryn_desired_request asked = {
            .paragraph = r.paragraph,
            .key = r.record->key,
            .face = r.record->face,
            .script = r.record->script,
            .shaping_direction = r.record->direction,
            .units_per_em = r.record->units_per_em,
            .tab = r.record->cluster_count == 1 &&
                   (litryn_typesetting_cluster_at(&b->text, r.first_cluster).flags &
                    LITRYN_TYPESETTING_CLUSTER_TAB),
            .drop_cap = r.record->drop_cap != 0};
        litryn_desired_spacing d = {0};
        TRY(b->desired.fn(b->desired.user, &asked, &d));
        TRY(litryn_vector_append(&b->desired.runs, &d, 1));
        *any |= d.word || d.letter;
        b->desired.negative |= d.letter < 0;
    }
    return LITRYN_OK;
}

/* Paragraph q's desired spacing (builder.desired). */
static litryn_result desired_make(builder *b, const litryn_typesetting_paragraph *q)
{
    b->desired.first = b->desired.past = 0; /* No paragraph's until it is whole. */
    litryn_vector_clear(&b->desired.points);
    bool any;
    TRY(desired_ask(b, q, &any));
    size_t first;
    size_t past;
    paragraph_clusters(b, q, &first, &past);
    const litryn_desired_spacing *runs = b->desired.runs.data;
    litryn_text_itemization_view items;
    litryn_text_cursor text = {0};
    desired_point at = {0};
    litryn_desired_class next = {0};
    if (any)
    {
        TRY(litryn_text_itemization_get(b->text.itemization, &items));
        TRY(litryn_vector_reserve(&b->desired.points, past - first + 1));
        TRY(litryn_vector_append(&b->desired.points, &at, 1));
        TRY(desired_class(b, &items, &text, first, runs[0].letter, &next));
    }
    for (size_t i = first; any && i < past; ++i)
    {
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(&b->text, i);
        const litryn_i32 wanted = runs[c.run - q->first_run].word;
        litryn_layout_unit amount = 0;
        if (wanted && !(c.flags & LITRYN_TYPESETTING_CLUSTER_TAB) && c.logical_length == 1 &&
            litryn_text_byte_at(&items, &text, c.logical_start) == 0x20)
        {
            const litryn_typesetting_run *r = litryn_typesetting_run_at(&b->text, c.run).record;
            int64_t design = 0;
            for (size_t g = c.first_glyph; g < c.first_glyph + c.glyph_count; ++g)
            {
                design += litryn_typesetting_glyph_at(&b->text, g).x_advance;
            }
            TRY(litryn_desired_space_amount(design, &r->key, r->units_per_em, wanted, &amount));
            TRY(add_signed(at.word, amount, &at.word));
        }
        if (i + 1 < past)
        {
            const litryn_desired_class here = next;
            const size_t run = litryn_typesetting_cluster_at(&b->text, i + 1).run;
            TRY(desired_class(b, &items, &text, i + 1, runs[run - q->first_run].letter, &next));
            TRY(litryn_desired_pair(&here, &next, &amount));
            TRY(add_signed(at.letter, amount, &at.letter));
        }
        TRY(litryn_vector_append(&b->desired.points, &at, 1));
    }
    b->work.spaced_clusters += any ? past - first : 0;
    b->desired.first = first;
    b->desired.past = past;
    return LITRYN_OK;
}

/* The desired spacing before the clusters of the paragraph `cluster` is in and past them: (*out)[i]
 * before cluster b->desired.first + i. NULL where it has none. A cache as tracking_of's. */
static litryn_result desired_of(const builder *engine, size_t cluster, const desired_point **out)
{
    builder *b = (builder *)engine;
    *out = NULL;
    if (!b->desired.fn)
    {
        return LITRYN_OK;
    }
    if (cluster >= b->text.cluster_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (cluster < b->desired.first || cluster >= b->desired.past)
    {
        const litryn_typesetting_paragraph q = paragraph_of(b, cluster);
        TRY(desired_make(b, &q));
    }
    *out = b->desired.points.length ? b->desired.points.data : NULL;
    return LITRYN_OK;
}

litryn_result litryn_flow_spacing_of(const litryn_flow_engine *b, size_t paragraph,
                                     litryn_flow_spacing *out)
{
    *out = (litryn_flow_spacing){0};
    if (paragraph >= b->text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_paragraph q = litryn_typesetting_paragraph_at(&b->text, paragraph);
    size_t first;
    size_t past;
    paragraph_clusters(b, &q, &first, &past);
    if (first < past)
    {
        const tracking_point *tracking;
        const desired_point *desired;
        TRY(tracking_of(b, first, past, &tracking));
        TRY(desired_of(b, first, &desired));
        out->floor = b->tracking.floor;
        out->desired = desired != NULL;
        TRY(prepare(b, paragraph));
        for (size_t r = q.first_run; r < q.first_run + q.run_count && !out->backward; ++r)
        {
            out->backward = ((const run_measure *)b->runs.data)[r].backward;
        }
        out->negative =
            out->backward || b->tracking.negative || (b->desired.fn && b->desired.negative);
    }
    return LITRYN_OK;
}

litryn_result litryn_flow_desired_class(const litryn_flow_engine *b, size_t cluster,
                                        litryn_desired_class *out)
{
    *out = (litryn_desired_class){0};
    const desired_point *d;
    TRY(desired_of(b, cluster, &d));
    if (!d)
    {
        return LITRYN_OK;
    }
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(b->text.itemization, &items));
    const litryn_desired_spacing *runs = b->desired.runs.data;
    const size_t run = litryn_typesetting_cluster_at(&b->text, cluster).run;
    litryn_text_cursor text = {0};
    return desired_class(b, &items, &text, cluster, runs[run - b->desired.first_run].letter, out);
}

litryn_result litryn_flow_desired_sum(const litryn_flow_engine *b, size_t first, size_t kept,
                                      size_t last, litryn_layout_unit *out)
{
    *out = 0;
    return first < last ? litryn_flow_desired_change(b, first, kept, first, last - 1, out)
                        : LITRYN_OK;
}

litryn_result litryn_flow_desired_change(const litryn_flow_engine *b, size_t word_from,
                                         size_t word_to, size_t letter_from, size_t letter_to,
                                         litryn_layout_unit *out)
{
    *out = 0;
    const desired_point *d;
    TRY(desired_of(b, letter_from, &d));
    if (!d)
    {
        return LITRYN_OK;
    }
    const size_t first = b->desired.first;
    const size_t past = b->desired.past;
    if (word_from < first || word_from > past || word_to < first || word_to > past ||
        letter_to < first || letter_to > past)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    int64_t word;
    TRY(difference(d[word_to - first].word, d[word_from - first].word, &word));
    int64_t letters;
    TRY(difference(d[letter_to - first].letter, d[letter_from - first].letter, &letters));
    return add_signed(word, letters, out);
}

static litryn_result create(litryn_allocator allocator, const litryn_linebreak_result *input,
                            litryn_layout_unit measure, bool lazy, litryn_flow_engine **out)
{
    litryn_flow_engine *b = NULL;
    TRY(litryn_allocate(allocator, sizeof(*b), _Alignof(litryn_flow_engine), (void **)&b));
    *b = (litryn_flow_engine){.allocator = allocator, .measure = measure, .lazy = lazy};
    litryn_result status = litryn_vector_init(&b->prepared, allocator, 1, 1);
    status = status == LITRYN_OK ? litryn_linebreak_get(input, &b->breaks) : status;
    if (status == LITRYN_OK)
    {
        status = litryn_typesetting_get(b->breaks.typesetting, &b->text);
    }
    litryn_vector *v[] = {&b->runs,
                          &b->clusters,
                          &b->candidates,
                          &b->scratch,
                          &b->radix_scratch,
                          &b->prefix_index.entries,
                          &b->prefix_index.maxima,
                          &b->distance_index.entries,
                          &b->distance_index.maxima,
                          &b->boundary_buckets,
                          &b->tracking.points,
                          &b->desired.points,
                          &b->desired.runs};
    const size_t sizes[] = {sizeof(run_measure),
                            sizeof(cluster_measure),
                            sizeof(candidate),
                            sizeof(SBUInt32),
                            sizeof(entry),
                            sizeof(entry),
                            sizeof(size_t),
                            sizeof(entry),
                            sizeof(size_t),
                            sizeof(size_t),
                            sizeof(tracking_point),
                            sizeof(desired_point),
                            sizeof(litryn_desired_spacing)};
    const size_t aligns[] = {_Alignof(run_measure),
                             _Alignof(cluster_measure),
                             _Alignof(candidate),
                             _Alignof(SBUInt32),
                             _Alignof(entry),
                             _Alignof(entry),
                             _Alignof(size_t),
                             _Alignof(entry),
                             _Alignof(size_t),
                             _Alignof(size_t),
                             _Alignof(tracking_point),
                             _Alignof(desired_point),
                             _Alignof(litryn_desired_spacing)};
    for (size_t i = 0; i < 13 && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(v[i], allocator, sizes[i], aligns[i]);
    }
    /* One measure per run and cluster and at most one candidate per opportunity: room at once
     * spares growth copying them again (about 30 MB per engine at 440 pages). */
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&b->runs, b->text.run_count);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&b->clusters, b->text.cluster_count);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&b->candidates, b->breaks.opportunity_count);
    }
    if (status == LITRYN_OK && !lazy)
    {
        status = measurements(b, 0, b->text.run_count);
    }
    if (status == LITRYN_OK)
    {
        status = candidates(b);
    }
    if (status != LITRYN_OK)
    {
        litryn_flow_destroy(b);
    }
    else
    {
        *out = b;
    }
    return status;
}

litryn_result litryn_flow_create(litryn_allocator allocator, const litryn_linebreak_result *input,
                                 litryn_layout_unit measure, litryn_flow_engine **out)
{
    return create(allocator, input, measure, false, out);
}

litryn_result litryn_flow_create_lazy(litryn_allocator allocator,
                                      const litryn_linebreak_result *input,
                                      litryn_layout_unit measure, litryn_flow_engine **out)
{
    return create(allocator, input, measure, true, out);
}
