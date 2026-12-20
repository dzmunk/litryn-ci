#include "block_layout.h"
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

/* The driver's spaces: a paragraph chunk counts its lines and itself. */
enum
{
    SPACE_LINES,
    SPACE_PARAGRAPHS
};

typedef struct block_store block_store;

/* A paragraph chunk's record: its spacing. Its lines are line geometry's paragraph's, standing
 * where the chunk does. */
typedef struct block_record
{
    block_store *store;
    litryn_layout_unit before, after;
} block_record;

/* Records made together, stable where they stand. */
typedef struct record_block
{
    struct record_block *next;
    size_t capacity, used;
    block_record *records;
} record_block;

/* The records one build made, held by each of its records a sequence holds. */
struct block_store
{
    litryn_allocator allocator;
    size_t references;
    record_block *blocks;
};

struct litryn_block_layout_result
{
    litryn_allocator allocator;
    const litryn_line_geometry_result *geometry;
    litryn_driver_sequence *paragraphs;
    size_t line_count;
};

static void store_release(block_store *s)
{
    if (s && !--s->references)
    {
        for (record_block *k = s->blocks; k;)
        {
            record_block *next = k->next;
            litryn_deallocate(s->allocator, k->records, k->capacity * sizeof(block_record),
                              _Alignof(block_record));
            litryn_deallocate(s->allocator, k, sizeof(*k), _Alignof(record_block));
            k = next;
        }
        litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(block_store));
    }
}

static void record_hold(void *user, const void *record)
{
    (void)user;
    ++((const block_record *)record)->store->references;
}

static void record_drop(void *user, const void *record)
{
    (void)user;
    store_release(((const block_record *)record)->store);
}

static const litryn_driver_records records = {.hold = record_hold, .drop = record_drop};

/* A new record in the store, where it stays: a block of at least `wanted` when the last is full. */
static litryn_result record_new(block_store *s, size_t wanted, block_record **out)
{
    record_block *k = s->blocks;
    if (!k || k->used == k->capacity)
    {
        const size_t least = k ? (k->capacity < SIZE_MAX / 2 ? 2 * k->capacity : k->capacity) : 16;
        const size_t capacity = wanted > least ? wanted : least;
        if (capacity > SIZE_MAX / sizeof(block_record))
        {
            return LITRYN_ERROR_LIMIT;
        }
        record_block *made;
        TRY(litryn_allocate(s->allocator, sizeof(*made), _Alignof(record_block), (void **)&made));
        *made = (record_block){.next = k, .capacity = capacity};
        const litryn_result status =
            litryn_allocate(s->allocator, capacity * sizeof(block_record), _Alignof(block_record),
                            (void **)&made->records);
        if (status != LITRYN_OK)
        {
            litryn_deallocate(s->allocator, made, sizeof(*made), _Alignof(record_block));
            return status;
        }
        s->blocks = k = made;
    }
    *out = &k->records[k->used++];
    return LITRYN_OK;
}

static litryn_result add(litryn_layout_unit a, litryn_layout_unit b, litryn_layout_unit *out)
{
    if (a > INT64_MAX - b)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

typedef struct builder
{
    const litryn_block_layout_request *request;
    litryn_block_layout_result *result;
    litryn_block_layout_report report;
    litryn_line_geometry_view lines_view;
    litryn_line_geometry_reader lines;
    block_store *store; /* This build's records. */
    const litryn_driver_sequence *walked;
} builder;

/* The spacing paragraph pi asks, of its line geometry paragraph p. */
static litryn_result ask_spacing(builder *b, size_t pi, const litryn_line_geometry_paragraph *p,
                                 litryn_block_layout_spacing *out)
{
    *out = (litryn_block_layout_spacing){0};
    if (!b->request->spacing)
    {
        return LITRYN_OK;
    }
    const litryn_block_layout_spacing_request request = {.geometry = b->request->geometry,
                                                         .paragraph = pi,
                                                         .input_paragraph = p->input_paragraph,
                                                         .line_count = p->line_count,
                                                         .content_extent = p->block_extent};
    ++b->report.work.spacing_policy_calls;
    return b->request->spacing(b->request->spacing_user, &request, out);
}

/* Paragraph pi made, its first line *line (moved past its lines), appended to the build as a
 * chunk made from node `identity` (its line geometry paragraph's). Its lines are checked to stand
 * one after another from zero to its extent. Invalid spacing stops the build, the outcome set,
 * and refuses the walk. */
static litryn_result make_paragraph(builder *b, litryn_driver_build *build, size_t pi, size_t *line,
                                    litryn_u64 identity, size_t wanted)
{
    if (pi >= b->lines_view.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_geometry_paragraph p = litryn_line_geometry_read_paragraph(&b->lines, pi);
    if (p.first_line != *line || p.first_line > b->lines_view.line_count ||
        p.line_count > b->lines_view.line_count - p.first_line || p.block_extent < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit end = 0;
    for (size_t i = 0; i < p.line_count; ++i)
    {
        const litryn_line_geometry_line l =
            litryn_line_geometry_line_at(&b->lines, p.first_line + i);
        if (l.paragraph != pi || l.input_line != p.first_line + i || l.block_start != end ||
            l.baseline < l.block_start || l.block_end < l.baseline)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        end = l.block_end;
    }
    if (end != p.block_extent)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_block_layout_spacing s;
    TRY(ask_spacing(b, pi, &p, &s));
    if (s.before < 0 || s.after < 0)
    {
        b->report.outcome = LITRYN_BLOCK_LAYOUT_INVALID_SPACING;
        b->report.paragraph = pi;
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Stopped: the outcome says why. */
    }
    litryn_layout_unit outer;
    TRY(add(s.before, p.block_extent, &outer));
    TRY(add(outer, s.after, &outer));
    block_record *x;
    TRY(record_new(b->store, wanted, &x));
    *x = (block_record){.store = b->store, .before = s.before, .after = s.after};
    litryn_block_layout_work *w = &b->report.work;
    ++w->paragraphs;
    w->lines += p.line_count;
    w->zero_spacing_paragraphs += !s.before && !s.after;
    w->nonzero_before += s.before != 0;
    w->nonzero_after += s.after != 0;
    w->empty_paragraphs += p.line_count == 0;
    w->max_lines_per_paragraph =
        p.line_count > w->max_lines_per_paragraph ? p.line_count : w->max_lines_per_paragraph;
    *line += p.line_count;
    const size_t counts[LITRYN_DRIVER_SPACES] = {[SPACE_LINES] = p.line_count,
                                                 [SPACE_PARAGRAPHS] = 1};
    TRY(litryn_driver_build_chunk(build, identity, counts, NULL));
    return litryn_driver_build_record(build, x);
}

/* A paragraph chunk reads no value by name: its inputs are its line geometry paragraph and its
 * spacing, which the change states. */
static litryn_result paragraphs_read(void *user, litryn_u64 name, const unsigned char **value,
                                     size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false;
    return LITRYN_OK;
}

/* The stage's make: the paragraphs standing now where chunks [at, *end) of the walked sequence
 * stood, from the one the bases name to the one whose line geometry paragraph the walked
 * sequence's chunk *end is of; for the oracle, the one paragraph checked. */
static litryn_result paragraphs_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                                     unsigned why, const void *prefix, const size_t *bases,
                                     bool *made)
{
    builder *b = user;
    (void)prefix;
    const size_t from = bases[SPACE_PARAGRAPHS];
    *made = true;
    if (why & LITRYN_DRIVER_VERIFY)
    {
        litryn_driver_chunk checked;
        TRY(litryn_driver_sequence_chunk(b->walked, at, &checked));
        /* The oracle's making counts in no work. */
        const litryn_block_layout_work work = b->report.work;
        size_t line = bases[SPACE_LINES];
        const litryn_result s = make_paragraph(b, build, from, &line, checked.identity, 1);
        b->report.work = work;
        return s;
    }
    size_t to = b->lines_view.paragraph_count;
    if (*end < litryn_driver_sequence_count(b->walked))
    {
        litryn_driver_chunk next;
        TRY(litryn_driver_sequence_chunk(b->walked, *end, &next));
        to = litryn_line_geometry_named(b->request->geometry, next.identity);
    }
    if (to == SIZE_MAX || to < from)
    {
        *made = false;
        return LITRYN_OK;
    }
    size_t line = bases[SPACE_LINES];
    for (size_t pi = from; pi < to; ++pi)
    {
        TRY(make_paragraph(b, build, pi, &line,
                           litryn_line_geometry_identity(b->request->geometry, pi), to - pi));
    }
    return LITRYN_OK;
}

static void paragraph_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    /* Equal chunks are one paragraph's (paragraph_equal): its identity finds the candidate. */
    const block_record *x = chunk->record;
    *shape = chunk->identity * 0x9e3779b97f4a7c15u ^ (litryn_u64)x->before * 0xc2b2ae3d27d4eb4fu ^
             (litryn_u64)x->after ^ (litryn_u64)chunk->count[SPACE_LINES] << 17;
}

static litryn_result paragraph_equal(void *user, const litryn_driver_chunk *made,
                                     const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    const block_record *x = made->record;
    const block_record *y = candidate->record;
    *equal =
        made->identity == candidate->identity && x->before == y->before && x->after == y->after;
    return LITRYN_OK;
}

/* Every paragraph made, in a sequence of its own. */
static litryn_result make_all(builder *b, litryn_driver_sequence **out)
{
    litryn_driver_build build;
    TRY(litryn_driver_build_init_records(&build, b->result->allocator, 0, NULL, &records,
                                         b->request->ids));
    litryn_result s = LITRYN_OK;
    const size_t n = b->lines_view.paragraph_count;
    size_t line = 0;
    for (size_t pi = 0; s == LITRYN_OK && pi < n; ++pi)
    {
        s = make_paragraph(b, &build, pi, &line,
                           litryn_line_geometry_identity(b->request->geometry, pi), n - pi);
    }
    s = s == LITRYN_OK ? litryn_driver_build_commit(&build, out) : s;
    litryn_driver_build_destroy(&build);
    return s;
}

/* The first line geometry paragraph whose input paragraph is `input` or later. */
static size_t paragraph_from(builder *b, size_t input)
{
    size_t lo = 0;
    size_t hi = b->lines_view.paragraph_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_line_geometry_read_paragraph(&b->lines, mid).input_paragraph < input)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* Named in `change`, the last sequence's paragraphs whose spacing may differ: with spacing stated,
 * the paragraphs of its ranges (those line geometry took are the last ones'; the others are named
 * already); otherwise each the walk would take whose spacing asked now is not its record's. */
static litryn_result spacing_changed(builder *b, litryn_vector *change)
{
    const litryn_block_layout_request *q = b->request;
    if (q->spacing_stated)
    {
        if (q->spacing_range_count && !q->spacing_ranges)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t last = 0;
        for (size_t r = 0; r < q->spacing_range_count; ++r)
        {
            const size_t first = q->spacing_ranges[2 * r];
            const size_t end = q->spacing_ranges[2 * r + 1];
            if (first > end || first < last)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            last = end;
            const size_t to = paragraph_from(b, end);
            for (size_t pi = paragraph_from(b, first); pi < to; ++pi)
            {
                const litryn_u64 identity = litryn_line_geometry_identity(q->geometry, pi);
                TRY(litryn_vector_append(change, &identity, 1));
            }
        }
        return LITRYN_OK;
    }
    litryn_driver_cursor cursor;
    TRY(litryn_driver_cursor_begin(b->walked, 0, &cursor));
    litryn_driver_chunk chunk;
    for (; litryn_driver_cursor_chunk(&cursor, &chunk); litryn_driver_cursor_next(&cursor))
    {
        const size_t pi = litryn_line_geometry_named(q->geometry, chunk.identity);
        if (pi == SIZE_MAX)
        {
            continue; /* Its line geometry paragraph is made again: so is it. */
        }
        const litryn_line_geometry_paragraph p = litryn_line_geometry_read_paragraph(&b->lines, pi);
        litryn_block_layout_spacing s;
        TRY(ask_spacing(b, pi, &p, &s));
        const block_record *x = chunk.record;
        ++b->report.work.counted.compared;
        if (s.before != x->before || s.after != x->after)
        {
            TRY(litryn_vector_append(change, &chunk.identity, 1));
        }
    }
    return LITRYN_OK;
}

/* The paragraphs: previous's walked where line geometry took their lines, else every one made. */
static litryn_result build(builder *b)
{
    const litryn_block_layout_request *q = b->request;
    const litryn_line_geometry_result *from = NULL;
    litryn_driver_change named = {0};
    TRY(litryn_line_geometry_walk(q->geometry, &from, &named));
    litryn_driver_sequence *out = NULL;
    litryn_result s = LITRYN_OK;
    if (q->previous && from && q->previous->geometry == from && q->previous->paragraphs)
    {
        b->walked = q->previous->paragraphs;
        litryn_vector change;
        TRY(litryn_vector_init(&change, b->result->allocator, sizeof(litryn_u64),
                               _Alignof(litryn_u64)));
        s = litryn_vector_append(&change, named.identities, named.count);
        s = s == LITRYN_OK ? spacing_changed(b, &change) : s;
        if (s == LITRYN_OK)
        {
            const litryn_driver_change stated = {.identities = change.data, .count = change.length};
            const litryn_driver_stage stage = {.user = b,
                                               .read = paragraphs_read,
                                               .make = paragraphs_make,
                                               .shape = paragraph_shape,
                                               .equal = paragraph_equal,
                                               .ids = q->ids,
                                               .verify = q->verify};
            litryn_driver_report report;
            s = litryn_driver_walk(b->result->allocator, b->walked, &stated, &stage, &report, &out);
            if (s == LITRYN_OK)
            {
                litryn_driver_report_count(&report, &b->report.work.counted);
                b->report.work.counted.made = 0; /* Its lines made are counted. */
            }
        }
        litryn_vector_destroy(&change);
    }
    if (s == LITRYN_OK && !out && b->report.outcome == LITRYN_BLOCK_LAYOUT_READY)
    {
        b->walked = NULL;
        s = make_all(b, &out);
    }
    if (s != LITRYN_OK && b->report.outcome != LITRYN_BLOCK_LAYOUT_READY)
    {
        s = LITRYN_OK; /* Stopped by invalid spacing. */
    }
    if (s != LITRYN_OK || b->report.outcome != LITRYN_BLOCK_LAYOUT_READY)
    {
        litryn_driver_sequence_drop(out);
        return s;
    }
    b->result->paragraphs = out;
    size_t totals[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(out, totals);
    if (litryn_driver_sequence_count(out) != b->lines_view.paragraph_count ||
        totals[SPACE_LINES] != b->lines_view.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->result->line_count = totals[SPACE_LINES];
    b->report.work.carried_paragraphs = b->lines_view.paragraph_count - b->report.work.paragraphs;
    return LITRYN_OK;
}

litryn_result litryn_block_layout_build(litryn_allocator allocator,
                                        const litryn_block_layout_request *q,
                                        litryn_block_layout_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !q || !q->geometry || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.request = q, .report = {.paragraph = SIZE_MAX}};
    TRY(litryn_line_geometry_get(q->geometry, &b.lines_view));
    b.lines = (litryn_line_geometry_reader){.view = &b.lines_view};
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_block_layout_result),
                        (void **)&b.result));
    *b.result = (litryn_block_layout_result){.allocator = allocator, .geometry = q->geometry};
    litryn_result status =
        litryn_allocate(allocator, sizeof(*b.store), _Alignof(block_store), (void **)&b.store);
    if (status == LITRYN_OK)
    {
        *b.store = (block_store){.allocator = allocator, .references = 1};
        status = build(&b);
    }
    store_release(b.store); /* Its records hold it. */
    if (status != LITRYN_OK || b.report.outcome != LITRYN_BLOCK_LAYOUT_READY)
    {
        litryn_block_layout_destroy(b.result);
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

void litryn_block_layout_destroy(litryn_block_layout_result *r)
{
    if (!r)
    {
        return;
    }
    litryn_driver_sequence_drop(r->paragraphs);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_block_layout_result));
}

litryn_result litryn_block_layout_share(litryn_allocator allocator,
                                        const litryn_block_layout_result *r,
                                        litryn_block_layout_result **out)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_block_layout_result *s;
    TRY(litryn_allocate(allocator, sizeof(*s), _Alignof(litryn_block_layout_result), (void **)&s));
    *s = *r;
    s->allocator = allocator;
    litryn_driver_sequence_hold(s->paragraphs);
    *out = s;
    return LITRYN_OK;
}

litryn_result litryn_block_layout_get(const litryn_block_layout_result *r,
                                      litryn_block_layout_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_block_layout_view){
        .geometry = r->geometry,
        .result = r,
        .paragraph_count = r->paragraphs ? litryn_driver_sequence_count(r->paragraphs) : 0,
        .line_count = r->line_count};
    return LITRYN_OK;
}

bool litryn_block_layout_equal(const litryn_block_layout_result *a,
                               const litryn_block_layout_result *b)
{
    if (!a || !b || !a->paragraphs || !b->paragraphs ||
        litryn_driver_sequence_count(a->paragraphs) !=
            litryn_driver_sequence_count(b->paragraphs) ||
        a->line_count != b->line_count)
    {
        return false;
    }
    litryn_driver_cursor x;
    litryn_driver_cursor y;
    if (litryn_driver_cursor_begin(a->paragraphs, 0, &x) != LITRYN_OK ||
        litryn_driver_cursor_begin(b->paragraphs, 0, &y) != LITRYN_OK)
    {
        return false;
    }
    litryn_driver_chunk p;
    litryn_driver_chunk q;
    while (litryn_driver_cursor_chunk(&x, &p))
    {
        if (!litryn_driver_cursor_chunk(&y, &q))
        {
            return false;
        }
        const block_record *u = p.record;
        const block_record *v = q.record;
        if (p.count[SPACE_LINES] != q.count[SPACE_LINES] || u->before != v->before ||
            u->after != v->after)
        {
            return false;
        }
        litryn_driver_cursor_next(&x);
        litryn_driver_cursor_next(&y);
    }
    return true;
}

litryn_result litryn_block_layout_read(const litryn_block_layout_result *r,
                                       litryn_block_layout_reader *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_block_layout_reader){
        .geometry = r->geometry,
        .paragraph_count = r->paragraphs ? litryn_driver_sequence_count(r->paragraphs) : 0,
        .line_count = r->line_count,
        .result = r};
    TRY(litryn_line_geometry_get(r->geometry, &out->lines_view));
    out->lines = (litryn_line_geometry_reader){.view = &out->lines_view};
    return LITRYN_OK;
}

/* Paragraph pi's record, the reader's cursor moved to it. */
static const block_record *record_at(litryn_block_layout_reader *r, size_t pi)
{
    if (r->at.record && r->at.index == pi)
    {
        return r->at.record;
    }
    if (r->at.record && r->at.index + 1 == pi)
    {
        litryn_driver_cursor_next(&r->cursor);
    }
    else if (litryn_driver_cursor_begin(r->result->paragraphs, pi, &r->cursor) != LITRYN_OK)
    {
        r->at = (litryn_driver_chunk){0};
        return NULL;
    }
    if (!litryn_driver_cursor_chunk(&r->cursor, &r->at))
    {
        r->at = (litryn_driver_chunk){0};
    }
    return r->at.record;
}

litryn_block_layout_paragraph litryn_block_layout_paragraph_at(litryn_block_layout_reader *r,
                                                               size_t paragraph)
{
    const litryn_line_geometry_paragraph p =
        litryn_line_geometry_read_paragraph(&r->lines, paragraph);
    const block_record *x = record_at(r, paragraph);
    const litryn_layout_unit before = x ? x->before : 0;
    const litryn_layout_unit after = x ? x->after : 0;
    /* The sums were checked when the record was made. */
    return (litryn_block_layout_paragraph){.input_paragraph = p.input_paragraph,
                                           .first_line = p.first_line,
                                           .line_count = p.line_count,
                                           .before = before,
                                           .after = after,
                                           .content_start = before,
                                           .content_end = before + p.block_extent,
                                           .outer_end = before + p.block_extent + after};
}

litryn_block_layout_line litryn_block_layout_line_at(litryn_block_layout_reader *r, size_t line)
{
    const litryn_line_geometry_line l = litryn_line_geometry_line_at(&r->lines, line);
    const block_record *x = record_at(r, l.paragraph);
    const litryn_layout_unit before = x ? x->before : 0;
    return (litryn_block_layout_line){.input_line = line,
                                      .paragraph = l.paragraph,
                                      .block_start = before + l.block_start,
                                      .baseline = before + l.baseline,
                                      .block_end = before + l.block_end};
}
