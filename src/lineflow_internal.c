#include "lineflow_internal.h"
#include "paragraph_results.h"
#include "tab_stop.h"
#include "typesetting_rows.h"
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
} run_measure;

/* What a row says of the runs that start in it (litryn_row_read), but for how far its last one goes
 * on past it: how wide the others are together; the least fixed letter spacing one of them asks
 * for, zero for none, and one past the first cluster of the first that asks, counted from the first
 * run's; and whether one asks for less than none (NEGATIVE), and some cluster of the row advances
 * less than nothing (BACKWARD). */
typedef struct row_runs
{
    litryn_u64 width;
    litryn_layout_unit floor;
    litryn_u32 tracked, flags;
} row_runs;

enum
{
    ROW_RUNS_NEGATIVE = 1,
    ROW_RUNS_BACKWARD = 2
};

/* What a cluster's run advances before it and with it. */
typedef struct cluster_measure
{
    int64_t before, after;
} cluster_measure;

/* A row of the shaping: what the run going on into it advances before it, zero without one, how
 * wide the runs of its paragraph before the first that starts in it are (prepare), and where the
 * measures of its clusters stand, which they do in its `era` alone (cluster_measured). */
typedef struct row_measure
{
    int64_t before;
    litryn_u64 distance;
    litryn_u32 at, era;
} row_measure;

/* The measures of clusters that stand at once: a search reads those near the lines it looks at, so
 * past this many they start over, and a row read again is measured again. */
enum
{
    MEASURED_AT_ONCE = 16384
};

typedef struct point
{
    size_t run;
    int64_t prefix;
    litryn_u64 distance;
    bool aligned;
} point;

/* What the index's widths lack (LANGUAGE §6) before a cluster, of the clusters from the first one
 * with a point on: the fixed letter spacing of the tracked ones, one plus the last tracked one's
 * index (zero for none), the desired word spacing, and the desired letter spacing of the pairs that
 * start there. */
typedef struct spacing_point
{
    int64_t fixed, word, letter;
    size_t last;
} spacing_point;

/* What a run asks for: how much fixed letter spacing each of its clusters takes that takes any, and
 * its desired spacing. */
typedef struct run_spacing
{
    const litryn_typesetting_run *run;
    litryn_layout_unit fixed;
    litryn_desired_spacing desired;
} run_spacing;

/* A cluster as its spacing is told from. Shaped text is original, so its logical bytes are the ones
 * composition displays. */
typedef struct spaced_cluster
{
    const run_spacing *asked; /* By its run. */
    int64_t design;           /* What its glyphs advance together. */
    bool space, tab, joined;  /* It is one word space, or a tab, or ends inside a grapheme. */
    litryn_desired_class
        letter; /* Its desired letter spacing's (litryn_desired_letter_eligible). */
} spaced_cluster;

/* The points of clusters made at once, the least there are of them ahead. */
#define SPACED_AHEAD 64

typedef struct candidate
{
    litryn_linebreak_opportunity opportunity;
    point position;
    size_t next_safe, next_deferred;
    bool deferred;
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
    const litryn_typesetting_result *input;
    litryn_typesetting_view text;
    litryn_lineflow_work work;
    litryn_vector runs, clusters, radix_scratch;
    /* The candidates of the opportunities of the paragraph a segment was last in (SIZE_MAX for
     * none): a plan composed whole, which selects nothing, has none. */
    size_t segmented;
    litryn_vector candidates;
    index_table prefix_index, distance_index;

    /* What the index's widths lack (LANGUAGE §6) in the paragraph whose clusters are [begin, end),
     * the last a query reached: what each of its runs asks for, those from first_run on, and a
     * point at each cluster from `first` on as far as queries have read, and one past them
     * (spacing_of). */
    struct
    {
        litryn_desired_fn fn; /* NULL: the text has no desired spacing. */
        void *user;
        size_t begin, end, first_run, first;
        litryn_vector runs;   /* run_spacing; */
        litryn_vector points; /* spacing_point, none before a query reads one. */
        litryn_flow_spacing has;
    } spacing;

    /* The allowance of a text run depends on its size, units per em and this engine's measure. */
    struct
    {
        litryn_layout_unit size;
        litryn_u32 units_per_em;
        litryn_u64 allowance;
    } known[8];

    size_t known_count, known_next;
    /* All is measured when first read: where the rows of a paragraph stand in it, `prepared`
     * holding one flag per paragraph, from what they say of their runs (litryn_shape_row_advances,
     * row_runs), and the runs that start in a row, `placed` holding one flag per run, and its
     * clusters (row_measure). A search reads the paragraphs it searches, and of them the rows near
     * an edit. `stand`, `run_row`: the rows last measured, for their clusters and for their runs;
     * `era` counts from 1 how often the measures of clusters started over. */
    litryn_vector prepared, placed, rows;
    litryn_u32 era;
    /* What the rows of paragraph `asked_of` (SIZE_MAX for none), the last whose rows were placed,
     * say of its runs' letter spacing: `desired` they do not say. */
    size_t asked_of;
    litryn_flow_spacing asked;
    litryn_typesetting_stand stand;
    litryn_blocks_place run_row;
    const litryn_paragraph_result *said; /* litryn_row_reads.said, held. */
};

typedef litryn_flow_engine builder;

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

/* How wide `advance` units are at `size`; without units per em, of an object `size` wide. */
static litryn_result scaled_width(int64_t advance, litryn_layout_unit size, litryn_u32 units_per_em,
                                  litryn_layout_unit *out)
{
    if (!units_per_em)
    {
        *out = advance ? size : 0; /* Before its one cluster, or after it. */
        return LITRYN_OK;
    }
    litryn_layout_unit scaled;
    TRY(litryn_layout_scale_advance(advance, size, units_per_em, &scaled));
    if (scaled == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = scaled < 0 ? -scaled : scaled;
    return LITRYN_OK;
}

static litryn_result magnitude(int64_t advance, const run_measure *m,
                               const litryn_typesetting_run_view *run, litryn_layout_unit *out)
{
    const bool object = run->record->object;
    return scaled_width(advance, object ? m->object : m->size,
                        object ? 0 : run->record->units_per_em, out);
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

/* How wide run `run` is, its total measured, added to *distance: that of the runs before it in its
 * paragraph. Distances restart at each paragraph, since a line, a segment and every measure between
 * two points lie in one. */
static litryn_result run_distance(const run_measure *m, const litryn_typesetting_run_view *run,
                                  litryn_u64 *distance)
{
    litryn_layout_unit width;
    TRY(magnitude(m->total, m, run, &width));
    if ((litryn_u64)width > UINT64_MAX - *distance)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *distance += (litryn_u64)width;
    return LITRYN_OK;
}

/* A run's measure from what its clusters advance together: its size and total alone. */
static litryn_result run_sized(const litryn_typesetting_run_view *run, int64_t advance,
                               run_measure *out)
{
    run_measure m = {.total = advance};
    TRY(litryn_layout_from_length(run->record->key.size, &m.size));
    if (run->record->object && run->record->math)
    {
        TRY(litryn_layout_from_span(run->record->math_start, run->record->math_end, &m.object));
        if (run->cluster_count != 1)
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
        if (m.object < 0 || run->cluster_count != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (run->record->units_per_em == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    m.total += run->record->object; /* An object's one unit (run_measure). */
    *out = m;
    return LITRYN_OK;
}

/* The most a run's units may be for it to fit the engine's measure (allowance). */
static litryn_u64 run_allowance(builder *b, const litryn_typesetting_run_view *run,
                                const run_measure *m)
{
    if (run->record->object)
    {
        return m->object <= b->measure ? UINT64_C(1) << 63 : 0;
    }
    const size_t capacity = sizeof(b->known) / sizeof(b->known[0]);
    size_t k = 0;
    while (k < b->known_count &&
           (b->known[k].size != m->size || b->known[k].units_per_em != run->record->units_per_em))
    {
        ++k;
    }
    if (k == b->known_count)
    {
        k = b->known_count < capacity ? b->known_count++ : b->known_next++ % capacity;
        b->known[k].size = m->size;
        b->known[k].units_per_em = run->record->units_per_em;
        b->known[k].allowance = allowance(m, run, b->measure);
    }
    return b->known[k].allowance;
}

static bool tracking_asks(const litryn_typesetting_run *r)
{
    return r->key.tracking.numerator && !r->drop_cap;
}

/* The run a row's own begin with, as the text numbers them, and the engine (make_row_runs). */
typedef struct row_runs_maker
{
    const builder *b;
    size_t run;
} row_runs_maker;

static litryn_result make_row_runs(void *user, size_t row, litryn_allocator allocator,
                                   const litryn_vector *held, litryn_paragraph_result **out)
{
    const row_runs_maker *m = user;
    const litryn_shape_row *r = litryn_blocks_get(m->b->text.rows, row);
    row_runs made = {0};
    bool on;
    const litryn_shape_advance *a = litryn_shape_row_advances(r, &on);
    size_t first = 0; /* The cluster of the row the run starts at. */
    for (size_t i = 0; i < r->run_count + (size_t)on; ++i)
    {
        made.flags |= a[i].backward ? ROW_RUNS_BACKWARD : 0;
        if (i < on)
        {
            continue;
        }
        const litryn_typesetting_run_view run =
            litryn_typesetting_run_at(&m->b->text, m->run + (i - on));
        first = i == on ? run.first_cluster : first;
        if (tracking_asks(run.record))
        {
            litryn_layout_unit fixed;
            TRY(litryn_fixed_tracking_amount(&run.record->key, &fixed));
            made.floor = fixed < made.floor ? fixed : made.floor;
            made.tracked =
                made.tracked ? made.tracked : (litryn_u32)(run.first_cluster - first) + 1;
            made.flags |= run.record->key.tracking.negative ? ROW_RUNS_NEGATIVE : 0;
        }
        run_measure of;
        TRY(run_sized(&run, a[i].sum, &of));
        TRY(i + 1 < r->run_count + (size_t)on ? run_distance(&of, &run, &made.width) : LITRYN_OK);
    }
    const litryn_vector records = {.data = &made, .length = 1, .element_size = sizeof(made)};
    return litryn_paragraph_result_make_on(allocator, &records, held, out);
}

/* What row `r`, the text's `row`th, says of its runs, the first of them `run`. */
static litryn_result row_runs_of(builder *b, const litryn_shape_row *r, size_t row, size_t run,
                                 const row_runs **out)
{
    row_runs_maker maker = {.b = b, .run = run};
    litryn_row_reads reads = {.stage = LITRYN_ROW_READ_RUNS,
                              .settings = (const unsigned char *)"", /* It has none. */
                              .said = b->said,
                              .make = make_row_runs,
                              .maker = &maker};
    const litryn_paragraph_result *read;
    const litryn_result status = litryn_row_read(r, row, &reads, &read);
    b->said = reads.said;
    *out = status == LITRYN_OK ? litryn_paragraph_records(read) : NULL;
    return status;
}

/* Reads the rows of a paragraph: where they stand in it, and what they say of its runs' letter
 * spacing (builder.asked). */
static litryn_result read_rows(builder *b, size_t paragraph)
{
    const size_t past = litryn_shape_rows_paragraph(b->text.rows, paragraph + 1);
    row_measure *rows = b->rows.data;
    litryn_flow_spacing asked = {.tracked = SIZE_MAX};
    litryn_u64 distance = 0;
    int64_t total = 0; /* Of the run before `run`, as far as the rows are read, */
    size_t run = litryn_typesetting_start_at(&b->text, paragraph).first_run;
    bool open = false; /* where that is the paragraph's. */
    b->asked_of = SIZE_MAX;
    for (size_t row = litryn_shape_rows_paragraph(b->text.rows, paragraph); row < past; ++row)
    {
        const litryn_shape_row *r = litryn_blocks_get(b->text.rows, row);
        const row_runs *of;
        TRY(row_runs_of(b, r, row, run, &of));
        asked.floor = of->floor < asked.floor ? of->floor : asked.floor;
        asked.negative |= of->flags != 0;
        asked.backward |= (of->flags & ROW_RUNS_BACKWARD) != 0;
        bool on;
        const litryn_shape_advance *a = litryn_shape_row_advances(r, &on);
        if (on)
        {
            rows[row].before = total;
            TRY(add_signed(total, a->sum, &total));
        }
        if (!r->run_count)
        {
            continue;
        }
        if (of->tracked && asked.tracked == SIZE_MAX)
        {
            asked.tracked =
                litryn_typesetting_run_at(&b->text, run).first_cluster + of->tracked - 1;
        }
        if (open)
        {
            const litryn_typesetting_run_view last = litryn_typesetting_run_at(&b->text, run - 1);
            run_measure m;
            TRY(run_sized(&last, total, &m));
            TRY(run_distance(&m, &last, &distance));
        }
        rows[row].distance = distance;
        if (of->width > UINT64_MAX - distance)
        {
            return LITRYN_ERROR_LIMIT;
        }
        distance += of->width;
        run += r->run_count;
        total = a[on + r->run_count - 1].sum;
        open = true;
    }
    b->asked = asked;
    b->asked_of = paragraph;
    ((unsigned char *)b->prepared.data)[paragraph] = 1;
    return LITRYN_OK;
}

/* The rows of a paragraph read, once. The measures are a cache of the immutable shaping, so the
 * queries that read them stay queries: they prepare through a pointer to the engine they were
 * given. */
static litryn_result prepare(const builder *engine, size_t paragraph)
{
    builder *b = (builder *)engine;
    if (paragraph >= b->prepared.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return ((const unsigned char *)b->prepared.data)[paragraph] ? LITRYN_OK
                                                                : read_rows(b, paragraph);
}

/* The runs that start in the row where run `run` does, measured, each from where it stands in its
 * paragraph. */
static litryn_result place_runs(builder *b, size_t run)
{
    const litryn_shape_row *r = litryn_shape_row_of(b->text.rows, run, &b->run_row);
    const litryn_blocks_place *at = &b->run_row;
    const size_t first = at->prefix[LITRYN_SHAPE_RUNS];
    TRY(prepare(b, litryn_typesetting_run_at(&b->text, first).paragraph));
    litryn_u64 distance = ((const row_measure *)b->rows.data)[at->index].distance;
    bool on;
    const litryn_shape_advance *a = litryn_shape_row_advances(r, &on);
    a += on;
    for (size_t i = 0; i < r->run_count; ++i)
    {
        int64_t total = a[i].sum;
        /* The last one goes on into the rows after it. */
        for (size_t k = at->index + 1; i + 1 == r->run_count && k < b->rows.length; ++k)
        {
            const litryn_shape_row *next = litryn_blocks_get(b->text.rows, k);
            const litryn_shape_advance *more = litryn_shape_row_advances(next, &on);
            TRY(on ? add_signed(total, more->sum, &total) : LITRYN_OK);
            if (!on || next->run_count)
            {
                break;
            }
        }
        const litryn_typesetting_run_view view = litryn_typesetting_run_at(&b->text, first + i);
        run_measure m;
        TRY(run_sized(&view, total, &m));
        m.allowance = run_allowance(b, &view, &m);
        m.before = distance;
        TRY(run_distance(&m, &view, &distance));
        m.after = distance;
        ((run_measure *)b->runs.data)[first + i] = m;
        ++b->work.runs_measured;
    }
    memset((unsigned char *)b->placed.data + first, 1, r->run_count);
    return LITRYN_OK;
}

/* The measure of run `run` of the text, those that start in its row made when the first of them is
 * read. */
static litryn_result run_measured(const builder *engine, size_t run, const run_measure **out)
{
    builder *b = (builder *)engine;
    *out = (const run_measure *)b->runs.data + run;
    return ((const unsigned char *)b->placed.data)[run] ? LITRYN_OK : place_runs(b, run);
}

/* Room for the measures of `count` clusters of a row, at row->at. */
static litryn_result row_room(builder *b, row_measure *row, size_t count)
{
    if (b->clusters.length && count > MEASURED_AT_ONCE - b->clusters.length)
    {
        if (b->era == UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++b->era;
        litryn_vector_clear(&b->clusters);
    }
    if (count > UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_reserve(&b->clusters, b->clusters.length + count));
    row->at = (litryn_u32)b->clusters.length;
    return LITRYN_OK;
}

/* The measure of a cluster, those of its row made when the first of them is read. */
static litryn_result cluster_measured(const builder *engine, size_t cluster, cluster_measure *out)
{
    builder *b = (builder *)engine;
    litryn_typesetting_stand *s = &b->stand;
    if (!litryn_typesetting_piece_holds(&s->piece, LITRYN_TYPESETTING_CLUSTERS, cluster))
    {
        litryn_typesetting_stand_at(&b->text, s, LITRYN_TYPESETTING_CLUSTERS, cluster);
    }
    row_measure *row = &((row_measure *)b->rows.data)[s->place.index];
    const size_t first = s->piece.first[LITRYN_TYPESETTING_CLUSTERS];
    if (row->era == b->era)
    {
        *out = ((const cluster_measure *)b->clusters.data)[row->at + (cluster - first)];
        return LITRYN_OK;
    }
    const size_t end = s->piece.end[LITRYN_TYPESETTING_CLUSTERS];
    TRY(row_room(b, row, end - first));
    cluster_measure *all = (cluster_measure *)b->clusters.data + row->at;
    litryn_typesetting_run_view run = {0};
    int64_t total = 0;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_in(&s->piece, i);
        if (!run.record || c.run != run.index)
        {
            if (c.run >= b->text.run_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            run = litryn_typesetting_run_at(&b->text, c.run);
            TRY(prepare(b, run.paragraph));
            total = run.first_cluster < first ? row->before : 0;
        }
        all[i - first].before = total;
        for (size_t g = 0; g < c.glyph_count; ++g)
        {
            TRY(add_signed(total,
                           litryn_typesetting_glyph_in(&s->piece, c.first_glyph + g).x_advance,
                           &total));
        }
        total += run.record->object; /* An object's one unit (run_measure). */
        all[i - first].after = total;
        b->work.glyph_advances += c.glyph_count;
    }
    b->work.clusters_measured += end - first;
    b->clusters.length += end - first;
    row->era = b->era;
    *out = all[cluster - first];
    return LITRYN_OK;
}

static size_t cluster_lower(const builder *b, size_t boundary)
{
    return litryn_typesetting_cluster_lower(&b->text, boundary);
}

/* Whether index is cluster_lower(byte) and byte a cluster boundary, without a search. */
static bool found(const builder *b, size_t byte, size_t index)
{
    const size_t n = b->text.cluster_count;
    const size_t start =
        index < n ? litryn_typesetting_cluster_at(&b->text, index).logical_start : SIZE_MAX;
    if (index > n || start < byte)
    {
        return false;
    }
    /* The cluster before one that starts at `byte` ends there or earlier. */
    if (index == 0 || start == byte)
    {
        return true;
    }
    const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(&b->text, index - 1);
    return c.logical_start < byte && c.logical_start + c.logical_length <= byte;
}

static litryn_result point_from(const builder *b, size_t boundary, size_t index, point *out)
{
    point p = {.run = LITRYN_LINEFLOW_NONE, .aligned = true};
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
    cluster_measure cm;
    TRY(cluster_measured(b, selected, &cm));
    const litryn_typesetting_run_view source = litryn_typesetting_run_at(&b->text, c.run);
    p.aligned = before || boundary >= c.logical_start + c.logical_length;
    p.run = c.run;
    p.prefix = before ? cm.before : cm.after;
    if (p.aligned)
    {
        const run_measure *m;
        litryn_layout_unit width;
        TRY(run_measured(b, p.run, &m));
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
 * point at that end stands; no other run is one. */
static litryn_result run_before_in(const builder *b, size_t run, size_t in, litryn_u64 *out)
{
    const run_measure *m;
    if (run >= b->text.run_count || in >= b->text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_typesetting_run_at(&b->text, run).paragraph == in)
    {
        TRY(run_measured(b, run, &m));
        *out = m->before;
        return LITRYN_OK;
    }
    const litryn_typesetting_paragraph q = litryn_typesetting_paragraph_at(&b->text, in);
    if (!q.run_count || run != q.first_run + q.run_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(run_measured(b, run - 1, &m));
    *out = m->after;
    return LITRYN_OK;
}

/* An aligned point's distance counted in paragraph `in`'s runs (run_before_in), where it stands in
 * them. A paragraph without runs has one place, its start and end, where a point stands at the end
 * of the run before it or at the start of the run after it: 0. */
static litryn_result distance_in(const builder *b, point p, size_t in, litryn_u64 *out)
{
    if (p.run == LITRYN_LINEFLOW_NONE || in >= b->text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const run_measure *m;
    TRY(run_measured(b, p.run, &m));
    const litryn_typesetting_paragraph q = litryn_typesetting_paragraph_at(&b->text, in);
    if (!q.run_count)
    {
        *out = 0;
        return (p.run + 1 == q.first_run && p.distance == m->after) ||
                       (p.run == q.first_run && p.distance == m->before)
                   ? LITRYN_OK
                   : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u64 before;
    const litryn_u64 width = p.distance - m->before;
    TRY(run_before_in(b, p.run, in, &before));
    if (width > UINT64_MAX - before)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = before + width;
    return LITRYN_OK;
}

/* `design` of run `run`'s units as one measured fragment. */
static litryn_result fragment_of(const builder *b, size_t run, int64_t design,
                                 litryn_shaped_fragment *out)
{
    const litryn_typesetting_run_view r = litryn_typesetting_run_at(&b->text, run);
    const run_measure *m;
    TRY(run_measured(b, run, &m));
    *out = (litryn_shaped_fragment){.key = r.record->key,
                                    .face = r.record->face,
                                    .script = r.record->script,
                                    .shaping_direction = r.record->direction,
                                    .units_per_em = r.record->units_per_em,
                                    .origin_mask = 1,
                                    /* An object's is its glyph's: its unit is the index's alone. */
                                    .design_advance = r.record->object ? 0 : design};
    return magnitude(design, m, &r, &out->base_advance);
}

litryn_result litryn_flow_group(const litryn_flow_engine *b, size_t run,
                                const litryn_flow_side *from, const litryn_flow_side *to,
                                litryn_shaped_fragment *out)
{
    if (run >= b->text.run_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const run_measure *m;
    int64_t design;
    TRY(run_measured(b, run, &m));
    TRY(difference(to ? to->design : m->total, from ? from->design : 0, &design));
    return fragment_of(b, run, design, out);
}

litryn_result litryn_flow_visit_found(const litryn_flow_engine *b, size_t start, size_t first,
                                      size_t end, size_t last, litryn_shaped_fragment_fn visit,
                                      void *user)
{
    if (start > end || !visit || !found(b, start, first) || !found(b, end, last))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (first < last)
    {
        size_t ri = litryn_typesetting_cluster_at(&b->text, first).run;
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, ri);
        const litryn_typesetting_run_view *r = &r_at;
        size_t after = r->first_cluster + r->cluster_count;
        if (after > last)
        {
            after = last;
        }
        cluster_measure from;
        cluster_measure to;
        TRY(cluster_measured(b, first, &from));
        TRY(cluster_measured(b, after - 1, &to));
        int64_t design;
        litryn_shaped_fragment f;
        TRY(difference(to.after, from.before, &design));
        TRY(fragment_of(b, ri, design, &f));
        TRY(visit(user, &f, ri));
        first = after;
    }
    return LITRYN_OK;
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
    const run_measure *m = (const run_measure *)b->runs.data + start.run; /* As its point is. */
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

/* The candidates of paragraph p's opportunities, in place of another paragraph's. */
static litryn_result candidates(builder *b, size_t p)
{
    if (b->segmented == p)
    {
        return LITRYN_OK;
    }
    b->segmented = SIZE_MAX;
    TRY(prepare(b, p));
    litryn_vector_clear(&b->candidates);
    const litryn_typesetting_paragraph paragraph = litryn_typesetting_paragraph_at(&b->text, p);
    const size_t from = paragraph.first_scalar;
    size_t scalar = from; /* The first not before the last opportunity's boundary. */
    litryn_typesetting_reader reader =
        litryn_typesetting_read(&b->text, LITRYN_TYPESETTING_SCALARS);
    litryn_row_records breaks = litryn_linebreak_from(&b->text, p, paragraph.logical_start);
    for (litryn_linebreak_opportunity o; litryn_linebreak_next(&breaks, &o);)
    {
        while (
            scalar < b->text.scalar_count &&
            litryn_typesetting_scalar_in(litryn_typesetting_reader_piece(&reader, scalar), scalar)
                    .logical_start < o.logical_boundary)
        {
            ++scalar;
        }
        const bool shy =
            scalar > from && litryn_typesetting_scalar_in(
                                 litryn_typesetting_reader_piece(&reader, scalar - 1), scalar - 1)
                                     .value == 0x00ad;
        candidate c = {.opportunity = o,
                       .deferred = shy || o.safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE,
                       .reason =
                           shy ? LITRYN_LINEFLOW_SOFT_HYPHEN : LITRYN_LINEFLOW_UNSAFE_SHAPING};
        TRY(point_at(b, o.visible_end, &c.position));
        TRY(litryn_vector_append(&b->candidates, &c, 1));
        ++b->work.opportunities;
        b->work.deferred_candidates += c.deferred;
        b->work.reusable_candidates += !c.deferred;
    }
    b->segmented = p;
    return LITRYN_OK;
}

litryn_linebreak_opportunity litryn_flow_opportunity(const litryn_flow_engine *b, size_t i)
{
    return ((const candidate *)b->candidates.data)[i].opportunity;
}

litryn_result litryn_flow_segment(litryn_flow_engine *b, size_t paragraph, size_t first,
                                  size_t *out)
{
    TRY(candidates(b, paragraph));
    candidate *c = b->candidates.data;
    size_t last = first;
    while (last < b->candidates.length && c[last].opportunity.kind != LITRYN_LINEBREAK_MANDATORY)
    {
        ++last;
    }
    if (last >= b->candidates.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = last;
    litryn_vector_clear(&b->prefix_index.entries);
    litryn_vector_clear(&b->distance_index.entries);
    size_t safe = LITRYN_LINEFLOW_NONE;
    size_t deferred = LITRYN_LINEFLOW_NONE;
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
            TRY(distance_in(b, c[i].position, paragraph, &e.key));
            TRY(litryn_vector_append(&b->distance_index.entries, &e, 1));
        }
    }
    TRY(index_build(b, &b->prefix_index));
    return index_build(b, &b->distance_index);
}

/* The first scalar of the paragraph starting at `byte` or later, or its count. */
static size_t scalar_lower(const builder *b, const litryn_typesetting_paragraph *p, size_t byte)
{
    const size_t at = litryn_typesetting_scalar_lower(&b->text, byte);
    const size_t index = at > p->first_scalar ? at - p->first_scalar : 0;
    return index < p->scalar_count ? index : p->scalar_count;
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
    return found(b, byte, i);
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

/* A side of a stretch whose text there is run `run`'s, `before` of the run's units before it: all
 * but its part (side_part). */
static litryn_result side_of(const builder *b, size_t run, int64_t before, bool starts,
                             const litryn_flow_join *join, litryn_flow_side *out)
{
    const litryn_typesetting_run *r = litryn_typesetting_run_record(&b->text, run);
    const run_measure *m;
    TRY(run_measured(b, run, &m));
    *out = (litryn_flow_side){.run = run,
                              .design = before,
                              .distance = starts ? m->after : m->before,
                              .size = r->object ? m->object : m->size,
                              .units_per_em = r->object ? 0 : r->units_per_em};
    out->joins = join && join->run == run && !r->object && !r->tab_space && !r->drop_cap;
    if (out->joins)
    {
        out->joined = join->width;
        return starts ? difference(before, join->design, &out->design)
                      : add_signed(before, join->design, &out->design);
    }
    return LITRYN_OK;
}

/* Reads what a side's run and the glyphs joined there take where the other side is not in it. */
static litryn_result side_part(const builder *b, bool starts, litryn_flow_side *s)
{
    int64_t design = s->design;
    const run_measure *m;
    TRY(run_measured(b, s->run, &m));
    TRY(starts ? difference(m->total, s->design, &design) : LITRYN_OK);
    return scaled_width(design, s->size, s->units_per_em, &s->part);
}

static litryn_result cluster_side(const builder *b, size_t cluster, bool starts,
                                  const litryn_flow_join *join, litryn_flow_side *out)
{
    if (cluster >= b->text.cluster_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    cluster_measure m;
    TRY(cluster_measured(b, cluster, &m));
    const size_t run = litryn_typesetting_cluster_at(&b->text, cluster).run;
    return side_of(b, run, starts ? m.before : m.after, starts, join, out);
}

litryn_result litryn_flow_side_at(const litryn_flow_engine *b, size_t cluster, bool starts,
                                  const litryn_flow_join *join, litryn_flow_side *out)
{
    TRY(cluster_side(b, cluster, starts, join, out));
    return side_part(b, starts, out);
}

litryn_result litryn_flow_between(const litryn_flow_side *from, const litryn_flow_side *to,
                                  litryn_layout_unit *out)
{
    litryn_layout_unit width;
    if (from->run == to->run)
    {
        int64_t design;
        TRY(difference(to->design, from->design, &design));
        TRY(scaled_width(design, from->size, from->units_per_em, &width));
        TRY(difference(width, from->joined, &width));
        return difference(width, to->joined, out);
    }
    /* What its first run has of it, the whole runs after that one and what its last run has. */
    if (to->distance < from->distance)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (to->distance - from->distance > (litryn_u64)INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(difference(from->part, from->joined, &width));
    TRY(add_signed(width, (int64_t)(to->distance - from->distance), &width));
    TRY(add_signed(width, to->part, &width));
    return difference(width, to->joined, out);
}

static litryn_result measure_joined(const litryn_flow_engine *b, size_t start, size_t first,
                                    size_t end, size_t last, const litryn_flow_join *before,
                                    const litryn_flow_join *after, litryn_layout_unit *out)
{
    if (!b || !out || start > end || !found(b, start, first) || !found(b, end, last))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_flow_side from;
    litryn_flow_side to;
    if (first < last)
    {
        TRY(cluster_side(b, first, true, before, &from));
        TRY(cluster_side(b, last - 1, false, after, &to));
        if (from.run != to.run)
        {
            if (litryn_typesetting_run_at(&b->text, from.run).paragraph !=
                litryn_typesetting_run_at(&b->text, to.run).paragraph)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(side_part(b, true, &from));
            TRY(side_part(b, false, &to));
        }
        return litryn_flow_between(&from, &to, out);
    }
    *out = 0;
    if (start == end && before && after && before->run == after->run &&
        before->run < b->text.run_count)
    {
        /* No original text between them: no query has read the run's measure yet. */
        TRY(prepare(b, litryn_typesetting_run_at(&b->text, before->run).paragraph));
        TRY(side_of(b, before->run, 0, true, before, &from));
        TRY(side_of(b, before->run, 0, false, after, &to));
        return litryn_flow_between(&from, &to, out);
    }
    return LITRYN_OK;
}

litryn_result litryn_flow_measure_found(const litryn_flow_engine *b, size_t start, size_t first,
                                        size_t end, size_t last, litryn_layout_unit *out)
{
    return measure_joined(b, start, first, end, last, NULL, NULL, out);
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
    return measure_joined(b, start, first, end, last, before, after, out);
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
        *past = last.first_cluster + last.cluster_count;
    }
}

/* The paragraph of a cluster. */
static litryn_typesetting_paragraph paragraph_of(const builder *b, size_t cluster)
{
    const size_t run = litryn_typesetting_cluster_at(&b->text, cluster).run;
    return litryn_typesetting_paragraph_at(&b->text,
                                           litryn_typesetting_run_at(&b->text, run).paragraph);
}

/* What each run of paragraph q asks for (builder.spacing), if one may ask for any, and with it the
 * paragraph. */
static litryn_result spacing_asked(builder *b, const litryn_typesetting_paragraph *q)
{
    b->spacing.begin = b->spacing.end = 0; /* No paragraph's until it is whole. */
    b->spacing.first_run = q->first_run;
    litryn_vector_clear(&b->spacing.runs);
    litryn_vector_clear(&b->spacing.points);
    TRY(b->asked_of != q->input_paragraph ? read_rows(b, q->input_paragraph) : LITRYN_OK);
    litryn_flow_spacing has = b->asked;
    const bool asks = b->spacing.fn || has.tracked != SIZE_MAX;
    TRY(asks ? litryn_vector_reserve(&b->spacing.runs, q->run_count) : LITRYN_OK);
    for (size_t i = q->first_run; asks && i < q->first_run + q->run_count; ++i)
    {
        const litryn_typesetting_run_view r = litryn_typesetting_run_at(&b->text, i);
        run_spacing asked = {.run = r.record};
        TRY(tracking_asks(r.record) ? litryn_fixed_tracking_amount(&r.record->key, &asked.fixed)
                                    : LITRYN_OK);
        if (b->spacing.fn)
        {
            const litryn_desired_request request = {
                .paragraph = r.paragraph,
                .key = r.record->key,
                .face = r.record->face,
                .script = r.record->script,
                .shaping_direction = r.record->direction,
                .units_per_em = r.record->units_per_em,
                .tab = r.cluster_count == 1 &&
                       (litryn_typesetting_cluster_at(&b->text, r.first_cluster).flags &
                        LITRYN_TYPESETTING_CLUSTER_TAB),
                .drop_cap = r.record->drop_cap != 0};
            TRY(b->spacing.fn(b->spacing.user, &request, &asked.desired));
            has.desired |= asked.desired.word || asked.desired.letter;
            has.negative |= asked.desired.letter < 0;
        }
        TRY(litryn_vector_append(&b->spacing.runs, &asked, 1));
    }
    b->spacing.has = has;
    paragraph_clusters(b, q, &b->spacing.begin, &b->spacing.end);
    return LITRYN_OK;
}

/* Has builder.spacing be the paragraph's that `cluster` is in. */
static litryn_result spacing_paragraph(builder *b, size_t cluster)
{
    if (cluster >= b->text.cluster_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (cluster >= b->spacing.begin && cluster < b->spacing.end)
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_paragraph q = paragraph_of(b, cluster);
    return spacing_asked(b, &q);
}

/* Cluster i of the paragraph builder.spacing is of. */
static litryn_result spaced_at(builder *b, const litryn_text_itemization_view *items,
                               litryn_text_cursor *text, size_t i, spaced_cluster *out)
{
    litryn_typesetting_stand *s = &b->stand;
    if (!litryn_typesetting_piece_holds(&s->piece, LITRYN_TYPESETTING_CLUSTERS, i))
    {
        litryn_typesetting_stand_at(&b->text, s, LITRYN_TYPESETTING_CLUSTERS, i);
    }
    const litryn_typesetting_cluster c = litryn_typesetting_cluster_in(&s->piece, i);
    const run_spacing *asked =
        (const run_spacing *)b->spacing.runs.data + (c.run - b->spacing.first_run);
    *out = (spaced_cluster){.asked = asked,
                            .space = c.logical_length == 1 &&
                                     litryn_text_byte_at(items, text, c.logical_start) == 0x20,
                            .tab = (c.flags & LITRYN_TYPESETTING_CLUSTER_TAB) != 0,
                            .joined = (c.flags & LITRYN_TYPESETTING_CLUSTER_JOINED) != 0};
    for (size_t g = 0; g < c.glyph_count; ++g)
    {
        out->design += litryn_typesetting_glyph_in(&s->piece, c.first_glyph + g).x_advance;
    }
    if (!asked->desired.letter || out->tab)
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_run *r = asked->run;
    bool eligible = false;
    TRY(litryn_desired_letter_eligible(&r->key, r->units_per_em, out->design,
                                       c.logical_length && !out->space, true, &eligible));
    if (eligible)
    {
        out->letter = (litryn_desired_class){.face = r->face,
                                             .units_per_em = r->units_per_em,
                                             .size = r->key.size,
                                             .letter = asked->desired.letter};
    }
    return LITRYN_OK;
}

/* Goes on with the points of builder.spacing up to that before cluster `to`. A cluster takes fixed
 * letter spacing where its line goes on after it, as composition tells
 * (litryn_fixed_tracking_line): not a word space, a tab or a drop cap, not ending inside a grapheme
 * cluster, and some glyph advance in its unit (it and the JOINED clusters of its run before it).
 * What it takes is its run's, nothing where that asks for none. */
static litryn_result spacing_points(builder *b, size_t to)
{
    const bool tracks = b->spacing.has.tracked != SIZE_MAX;
    const size_t from = b->spacing.first + b->spacing.points.length - 1;
    litryn_text_itemization_view items;
    litryn_text_cursor text = {0};
    TRY(litryn_text_itemization_get(b->text.itemization, &items));
    TRY(litryn_vector_reserve(&b->spacing.points, to - b->spacing.first + 1));
    spacing_point at = ((const spacing_point *)b->spacing.points.data)[from - b->spacing.first];
    spaced_cluster next;
    TRY(spaced_at(b, &items, &text, from, &next));
    int64_t unit = 0; /* The advance of its unit's JOINED clusters. */
    for (size_t i = from; i > b->spacing.begin; --i)
    {
        spaced_cluster before;
        TRY(spaced_at(b, &items, &text, i - 1, &before));
        if (!before.joined || before.asked != next.asked)
        {
            break;
        }
        unit += before.design;
    }
    for (size_t i = from; i < to; ++i)
    {
        const spaced_cluster c = next;
        const run_spacing *asked = c.asked;
        unit += c.design;
        if (tracks && unit && !c.space && !c.tab && !c.joined && !asked->run->drop_cap)
        {
            TRY(add_signed(at.fixed, asked->fixed, &at.fixed));
            at.last = i + 1;
        }
        litryn_layout_unit amount;
        if (c.space && asked->desired.word)
        {
            TRY(litryn_desired_space_amount(c.design, &asked->run->key, asked->run->units_per_em,
                                            asked->desired.word, &amount));
            TRY(add_signed(at.word, amount, &at.word));
        }
        if (i + 1 < b->spacing.end)
        {
            TRY(spaced_at(b, &items, &text, i + 1, &next));
            TRY(litryn_desired_pair(&c.letter, &next.letter, &amount));
            TRY(add_signed(at.letter, amount, &at.letter));
        }
        unit = c.joined && next.asked == asked ? unit : 0;
        TRY(litryn_vector_append(&b->spacing.points, &at, 1));
        ++b->work.spaced_clusters;
    }
    return LITRYN_OK;
}

/* The spacing before clusters [first, last) of one paragraph and past them: (*out)[i] before
 * cluster first + i. NULL for no clusters, and where no run of the paragraph asks for any. The
 * points are a cache of the immutable shaping, as the measures are (prepare): what a search reads
 * lies together, so they go on from those there are, some clusters at once. A query from before the
 * first of them, or further past the last than there are of them, begins them again: there, and for
 * the former as many clusters earlier as there were. */
static litryn_result spacing_of(const builder *engine, size_t first, size_t last,
                                const spacing_point **out)
{
    builder *b = (builder *)engine;
    *out = NULL;
    if (first >= last)
    {
        return LITRYN_OK;
    }
    TRY(spacing_paragraph(b, first));
    if (last > b->spacing.end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!b->spacing.has.desired && b->spacing.has.tracked == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const size_t held = b->spacing.points.length;
    if (!held || first < b->spacing.first || first - b->spacing.first > 2 * held)
    {
        const size_t earlier = held && first < b->spacing.first ? held : 0;
        const size_t before = first - b->spacing.begin;
        litryn_vector_clear(&b->spacing.points);
        TRY(litryn_vector_append(&b->spacing.points, &(spacing_point){0}, 1));
        b->spacing.first = first - (earlier < before ? earlier : before);
    }
    const size_t past = b->spacing.first + b->spacing.points.length - 1;
    if (last > past)
    {
        const size_t ahead =
            b->spacing.end - past < SPACED_AHEAD ? b->spacing.end - past : (size_t)SPACED_AHEAD;
        TRY(spacing_points(b, last - past > ahead ? last : past + ahead));
    }
    *out = (const spacing_point *)b->spacing.points.data + (first - b->spacing.first);
    return LITRYN_OK;
}

/* The fixed letter spacing (LANGUAGE §6) of the clusters from one boundary to another, added to
 * *out; the line's last tracked cluster, `last` (tracking_last), takes none. */
static litryn_result tracking_add(const builder *b, size_t from, size_t to, size_t last,
                                  litryn_layout_unit *out)
{
    const size_t first = from < to ? cluster_lower(b, from) : 0;
    const size_t end = from < to ? cluster_lower(b, to) : 0;
    const spacing_point *t;
    TRY(spacing_of(b, first, end, &t));
    if (!t)
    {
        return LITRYN_OK;
    }
    int64_t sum = t[end - first].fixed - t[0].fixed;
    if (last != SIZE_MAX && last >= first && last < end)
    {
        sum -= t[last - first + 1].fixed - t[last - first].fixed;
    }
    return add_signed(*out, sum, out);
}

/* The index's width of [from, to), without tracking. */
static litryn_result interval_width(const builder *b, size_t from, size_t to,
                                    litryn_layout_unit *out)
{
    *out = 0;
    return from < to ? litryn_flow_measure_range(b, from, to, out) : LITRYN_OK;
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
    return r->logical_start + r->logical_length < end ? r->logical_start + r->logical_length : end;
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
        if (current.logical_start + current.logical_length <= segment)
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
    const spacing_point *t;
    TRY(spacing_of(b, first, last, &t));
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
                !litryn_tab_stop_next(
                    &stops, space, b->measure, pen,
                    (litryn_typesetting_start_at(&b->text, r->paragraph).base_level & 1u) != 0,
                    &stop, &align, &index))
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
                        litryn_typesetting_start_at(&b->text, r->paragraph).base_level, last,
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

/* Whether a run with some of clusters [from, to) asks for fixed letter spacing. */
static bool tracking_between(const builder *b, size_t from, size_t to)
{
    if (from >= to)
    {
        return false;
    }
    const size_t last = litryn_typesetting_cluster_at(&b->text, to - 1).run;
    size_t r = litryn_typesetting_cluster_at(&b->text, from).run;
    while (r < last && !tracking_asks(litryn_typesetting_run_record(&b->text, r)))
    {
        ++r;
    }
    return tracking_asks(litryn_typesetting_run_record(&b->text, r));
}

litryn_result litryn_flow_select(litryn_flow_engine *b, size_t paragraph, size_t start,
                                 size_t first, size_t last, size_t prefix_end,
                                 litryn_layout_unit prefix_width, const litryn_flow_join *before,
                                 litryn_flow_selection *out)
{
    *out = (litryn_flow_selection){0};
    if (paragraph != b->segmented || first > last || last >= b->candidates.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const candidate *c = b->candidates.data;
    const size_t finish = c[last].opportunity.visible_end;
    if (prefix_end < start || prefix_end > finish || prefix_width < 0)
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
    const bool tabs = tab_between(b, prefix_end, finish) || tracking_between(b, from, to);
    for (size_t k = last + 1; tabs && k-- > first;)
    {
        const size_t at = c[k].opportunity.visible_end;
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
            TRY(measure_joined(b, prefix_end, from, finish, to, before, NULL, &width));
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
            out->boundary = c[deferred].opportunity.logical_boundary;
            out->reason = c[deferred].reason;
            return LITRYN_OK;
        }
        chosen = c[first].next_safe;
        if (chosen == LITRYN_LINEFLOW_NONE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_linebreak_opportunity *o = &c[chosen].opportunity;
    size_t end = o->visible_end;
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
            TRY(measure_joined(b, prefix_end, from, end, cluster_lower(b, end), before, NULL,
                               &width));
        }
        if (width > INT64_MAX - prefix_width)
        {
            return LITRYN_ERROR_LIMIT;
        }
        width += prefix_width;
    }
    out->opportunity = chosen;
    out->boundary = o->logical_boundary;
    out->line = (litryn_lineflow_line){.paragraph = paragraph,
                                       .logical_start = start,
                                       .logical_length = end - start,
                                       .consumed_boundary = o->logical_boundary,
                                       .end = litryn_lineflow_end_of(o),
                                       .natural_advance = width,
                                       .max_inline_advance = b->measure,
                                       .overfull = width > b->measure};
    return LITRYN_OK;
}

/* Adds what follows a line's runs, those from `first` on, in logical order: to the last of them
 * where that has its level. */
static litryn_result bidi_add(litryn_vector *out, size_t first, litryn_lineflow_bidi_run r)
{
    litryn_lineflow_bidi_run *runs = out->data;
    if (out->length > first && runs[out->length - 1].level == r.level)
    {
        runs[out->length - 1].logical_length += r.logical_length;
        return LITRYN_OK;
    }
    return litryn_vector_push(out, &r, sizeof(r));
}

/* Gives the end of a line's runs, those from `first` on, r's level where rule L1 resets the text
 * from `from` to `to`, which a tab or the line's end ends. */
static litryn_result bidi_reset(const builder *b, litryn_vector *out, size_t first,
                                litryn_lineflow_bidi_run r, size_t from, size_t to)
{
    bool keeps;
    r.logical_start = litryn_typesetting_reset_start(&b->text, from, to, &keeps);
    r.logical_length = to - r.logical_start;
    if (!r.logical_length)
    {
        return LITRYN_OK;
    }
    litryn_lineflow_bidi_run *runs = out->data;
    while (out->length > first && runs[out->length - 1].logical_start >= r.logical_start)
    {
        --out->length;
    }
    if (out->length > first)
    {
        litryn_lineflow_bidi_run *last = &runs[out->length - 1];
        last->logical_length = r.logical_start - last->logical_start;
    }
    return bidi_add(out, first, r);
}

/* One past the invisible controls that come next after a tab, in the text from `at` to `end`. */
static size_t past_controls(const builder *b, size_t at, size_t end)
{
    for (size_t i = litryn_typesetting_scalar_lower(&b->text, at); at < end; ++i)
    {
        const litryn_typesetting_scalar s = litryn_typesetting_scalar_at(&b->text, i);
        if (litryn_typesetting_line_end_of(s.value) != LITRYN_TYPESETTING_END_FOLLOWS)
        {
            break;
        }
        at = s.logical_start + s.logical_length;
    }
    return at;
}

/* Turns runs [start, end) round. */
static void turned_round(litryn_lineflow_bidi_run *runs, size_t start, size_t end)
{
    for (; start + 1 < end; ++start)
    {
        const litryn_lineflow_bidi_run r = runs[start];
        runs[start] = runs[--end];
        runs[end] = r;
    }
}

/* Rule L2: turns round each stretch of runs at a level or above it, from the highest level down. */
static void bidi_order(litryn_lineflow_bidi_run *runs, size_t count)
{
    unsigned highest = 0;
    for (size_t i = 0; i < count; ++i)
    {
        highest = runs[i].level > highest ? runs[i].level : highest;
    }
    for (unsigned level = highest; level > 0; --level)
    {
        for (size_t start = 0; start < count; ++start)
        {
            size_t end = start;
            while (end < count && runs[end].level >= level)
            {
                ++end;
            }
            turned_round(runs, start, end);
            start = end;
        }
    }
}

/* Appends one logical line's runs in visual order (UAX #9), read from the line alone: its shaped
 * runs, each at the one level its paragraph's analysis gave it, but at the paragraph's own what
 * rule L1 resets: what ends the line, a tab and the spaces before it; invisible controls go with
 * what is reset before them. A tab is a run of its own, and a hard break, which ends its line, is
 * in none. A drop cap against its paragraph's direction (Latin opening a right-to-left paragraph)
 * stands apart, at the paragraph's start edge as one written in that direction does, the text after
 * it ordered without it. Callers associate their own clusters separately. */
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
    const size_t line_first = out->length;
    size_t first = line_first; /* Past a cap that stands apart. */
    const size_t stop = byte + length;
    const litryn_lineflow_bidi_run base = {.line = line, .level = p->base_level};
    size_t at = byte;
    size_t text = byte;    /* Where the text past the last tab begins, */
    bool embedded = false; /* and whether any of it is at another level than the paragraph's. */
    for (size_t i = litryn_typesetting_run_lower(&b->text, byte);
         at < stop && i < b->text.run_count; ++i)
    {
        const litryn_typesetting_run_view r = litryn_typesetting_run_at(&b->text, i);
        const size_t run_end = r.logical_start + r.logical_length;
        if (r.logical_start >= stop)
        {
            break;
        }
        if (run_end <= at)
        {
            continue; /* Controls after a tab. */
        }
        const bool tab =
            r.cluster_count == 1 && litryn_typesetting_cluster_at(&b->text, r.first_cluster).flags &
                                        LITRYN_TYPESETTING_CLUSTER_TAB;
        if (tab && embedded)
        {
            TRY(bidi_reset(b, out, first, base, text, at));
        }
        litryn_lineflow_bidi_run next = base;
        next.logical_start = at;
        at = tab ? past_controls(b, run_end, stop) : run_end < stop ? run_end : stop;
        next.logical_length = at - next.logical_start;
        next.level = tab ? base.level : r.record->level;
        if (r.record->drop_cap && ((next.level ^ base.level) & 1u))
        {
            TRY(litryn_vector_push(out, &next, sizeof(next)));
            first = out->length;
            text = at;
            continue;
        }
        TRY(bidi_add(out, first, next));
        text = tab ? at : text;
        embedded = !tab && (embedded || next.level != base.level);
    }
    if (at < stop)
    {
        litryn_lineflow_bidi_run next = base;
        next.logical_start = at;
        next.logical_length = stop - at;
        TRY(bidi_add(out, first, next));
    }
    if (embedded)
    {
        TRY(bidi_reset(b, out, first, base, text, stop));
    }
    litryn_lineflow_bidi_run *runs = (litryn_lineflow_bidi_run *)out->data + line_first;
    const size_t count = out->length - line_first;
    const size_t cap = first - line_first;
    bidi_order(runs, cap);
    bidi_order(runs + cap, count - cap);
    if (cap && (base.level & 1u))
    {
        turned_round(runs, 0, count);
        turned_round(runs, 0, count - cap);
        turned_round(runs, count - cap, count);
    }
    for (size_t i = 0; i < count; ++i)
    {
        runs[i].direction = runs[i].level & 1U ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
    }
    ++b->work.bidi_lines;
    b->work.bidi_runs += count;
    return LITRYN_OK;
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
    litryn_vector *v[] = {&b->runs,
                          &b->clusters,
                          &b->rows,
                          &b->candidates,
                          &b->radix_scratch,
                          &b->prefix_index.entries,
                          &b->prefix_index.maxima,
                          &b->distance_index.entries,
                          &b->distance_index.maxima,
                          &b->spacing.points,
                          &b->spacing.runs,
                          &b->prepared,
                          &b->placed};
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); ++i)
    {
        litryn_vector_destroy(v[i]);
    }
    litryn_paragraph_result_drop(b->said);
    litryn_deallocate(b->allocator, b, sizeof(*b), _Alignof(litryn_flow_engine));
}

bool litryn_flow_serves(const litryn_flow_engine *b, const litryn_typesetting_result *input,
                        litryn_layout_unit measure)
{
    return b && input == b->input && measure == b->measure;
}

litryn_result litryn_flow_tracking_span(const litryn_flow_engine *b, size_t first, size_t last,
                                        litryn_fixed_tracking_span *out)
{
    *out = (litryn_fixed_tracking_span){0};
    const spacing_point *t;
    TRY(spacing_of(b, first, last, &t));
    if (!t)
    {
        return LITRYN_OK;
    }
    out->sum = t[last - first].fixed - t[0].fixed;
    const size_t at = t[last - first].last;
    if (at > first)
    {
        out->last = t[at - first].fixed - t[at - 1 - first].fixed;
        out->any = true;
    }
    return LITRYN_OK;
}

void litryn_flow_desired_from(litryn_flow_engine *b, litryn_desired_fn fn, void *user)
{
    b->spacing.fn = fn;
    b->spacing.user = user;
    b->spacing.begin = b->spacing.end = 0;
}

litryn_result litryn_flow_spacing_of(const litryn_flow_engine *engine, size_t paragraph,
                                     litryn_flow_spacing *out)
{
    builder *b = (builder *)engine;
    *out = (litryn_flow_spacing){.tracked = SIZE_MAX};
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
        TRY(spacing_paragraph(b, first));
        *out = b->spacing.has;
    }
    return LITRYN_OK;
}

litryn_result litryn_flow_desired_class(const litryn_flow_engine *engine, size_t cluster,
                                        litryn_desired_class *out)
{
    builder *b = (builder *)engine;
    *out = (litryn_desired_class){0};
    if (!b->spacing.fn)
    {
        return LITRYN_OK;
    }
    TRY(spacing_paragraph(b, cluster));
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(b->text.itemization, &items));
    litryn_text_cursor text = {0};
    spaced_cluster c;
    TRY(spaced_at(b, &items, litryn_text_view_cursor(&items, &text), cluster, &c));
    *out = c.letter;
    return LITRYN_OK;
}

litryn_result litryn_flow_spacing_taken(const litryn_flow_engine *b, size_t cluster,
                                        litryn_layout_unit *out)
{
    *out = 0;
    const spacing_point *t;
    TRY(spacing_of(b, cluster, cluster + 1, &t));
    if (!t)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit amounts[] = {t[1].fixed - t[0].fixed, t[1].word - t[0].word, 0};
    litryn_desired_class pair;
    TRY(litryn_flow_desired_class(b, cluster, &pair));
    amounts[2] = pair.letter;
    for (size_t i = 0; i < sizeof(amounts) / sizeof(*amounts); ++i)
    {
        if (amounts[i] < 0 && *out > INT64_MAX + amounts[i])
        {
            return LITRYN_ERROR_LIMIT;
        }
        *out -= amounts[i] < 0 ? amounts[i] : 0;
    }
    return LITRYN_OK;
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
    const size_t ends[] = {word_from, word_to, letter_from, letter_to};
    size_t first = word_from;
    size_t past = word_from;
    for (size_t i = 1; i < sizeof(ends) / sizeof(*ends); ++i)
    {
        first = ends[i] < first ? ends[i] : first;
        past = ends[i] > past ? ends[i] : past;
    }
    *out = 0;
    const spacing_point *t;
    TRY(spacing_of(b, first, past, &t));
    if (!t)
    {
        return LITRYN_OK;
    }
    int64_t word;
    int64_t letters;
    TRY(difference(t[word_to - first].word, t[word_from - first].word, &word));
    TRY(difference(t[letter_to - first].letter, t[letter_from - first].letter, &letters));
    return add_signed(word, letters, out);
}

litryn_result litryn_flow_create(litryn_allocator allocator, const litryn_typesetting_result *input,
                                 litryn_layout_unit measure, litryn_flow_engine **out)
{
    litryn_flow_engine *b = NULL;
    TRY(litryn_allocate(allocator, sizeof(*b), _Alignof(litryn_flow_engine), (void **)&b));
    *b = (litryn_flow_engine){.allocator = allocator,
                              .measure = measure,
                              .input = input,
                              .segmented = SIZE_MAX,
                              .era = 1,
                              .asked_of = SIZE_MAX};
    litryn_result status = litryn_vector_init(&b->prepared, allocator, 1, 1);
    status = status == LITRYN_OK ? litryn_vector_init(&b->placed, allocator, 1, 1) : status;
    status = status == LITRYN_OK ? litryn_typesetting_get(input, &b->text) : status;
    litryn_vector *v[] = {&b->runs,
                          &b->clusters,
                          &b->rows,
                          &b->candidates,
                          &b->radix_scratch,
                          &b->prefix_index.entries,
                          &b->prefix_index.maxima,
                          &b->distance_index.entries,
                          &b->distance_index.maxima,
                          &b->spacing.points,
                          &b->spacing.runs};
    const size_t sizes[] = {sizeof(run_measure),   sizeof(cluster_measure), sizeof(row_measure),
                            sizeof(candidate),     sizeof(entry),           sizeof(entry),
                            sizeof(size_t),        sizeof(entry),           sizeof(size_t),
                            sizeof(spacing_point), sizeof(run_spacing)};
    const size_t aligns[] = {
        _Alignof(run_measure),   _Alignof(cluster_measure), _Alignof(row_measure),
        _Alignof(candidate),     _Alignof(entry),           _Alignof(entry),
        _Alignof(size_t),        _Alignof(entry),           _Alignof(size_t),
        _Alignof(spacing_point), _Alignof(run_spacing)};
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]) && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(v[i], allocator, sizes[i], aligns[i]);
    }
    /* One measure per run, and those of the clusters that stand at once: room for them now spares
     * growth copying them again, and a query allocates nothing. */
    const size_t runs = b->text.run_count;
    const size_t clusters = b->text.cluster_count;
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&b->runs, runs);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(
            &b->clusters, clusters < MEASURED_AT_ONCE ? clusters : (size_t)MEASURED_AT_ONCE);
    }
    const size_t paragraphs = b->text.paragraph_count;
    const size_t rows = status == LITRYN_OK ? b->text.rows->count : 0;
    status = status == LITRYN_OK
                 ? litryn_vector_reserve_exact(&b->prepared, paragraphs ? paragraphs : 1)
                 : status;
    status =
        status == LITRYN_OK ? litryn_vector_reserve_exact(&b->placed, runs ? runs : 1) : status;
    status = status == LITRYN_OK ? litryn_vector_reserve_exact(&b->rows, rows ? rows : 1) : status;
    if (status == LITRYN_OK)
    {
        memset(b->placed.data, 0, runs);
        b->placed.length = runs;
        memset(b->prepared.data, 0, paragraphs);
        b->prepared.length = paragraphs;
        memset(b->rows.data, 0, rows * sizeof(row_measure));
        b->rows.length = rows;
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
