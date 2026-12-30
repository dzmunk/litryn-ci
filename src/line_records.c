#include "line_records.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

enum
{
    LINES = LITRYN_LINE_STREAM_LINES,
    OPPORTUNITIES = LITRYN_LINE_STREAM_OPPORTUNITIES,
    ADJUSTMENTS = LITRYN_LINE_STREAM_ADJUSTMENTS,
    STREAMS = LITRYN_LINE_STREAMS,
    ROW = LITRYN_LINE_ROW,
    RECORD_ALIGN = _Alignof(max_align_t)
};

/* A row's records, each stream's one after the other in one allocation. */
typedef struct line_row
{
    const void *records[STREAMS];
    void *memory;
    size_t size;
} line_row;

/* What a chunk has before one of its lines: records of the lines' two other streams, and what a
 * directory counts. As many as a composition's records are, 32 bits hold them. */
typedef struct line_tally
{
    litryn_u32 opportunities, adjustments, adjusted, overfull;
} line_tally;

struct litryn_line_chunk
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector rows;    /* line_row */
    litryn_vector tallies; /* line_tally, before each line and past the last. */
};

static const line_tally *tally_at(const litryn_line_chunk *c, size_t line)
{
    return (const line_tally *)c->tallies.data + line;
}

/* How many records of a stream a chunk has before its line `line`, at most its lines' number. */
static size_t records_before(const litryn_line_chunk *c, size_t stream, size_t line)
{
    return stream == LINES           ? line
           : stream == OPPORTUNITIES ? tally_at(c, line)->opportunities
                                     : tally_at(c, line)->adjustments;
}

static void chunk_release(const litryn_line_chunk *c)
{
    litryn_line_chunk *m = (litryn_line_chunk *)(void *)c;
    if (m && !--m->references)
    {
        const line_row *rows = m->rows.data;
        for (size_t i = 0; i < m->rows.length; ++i)
        {
            litryn_deallocate(m->allocator, rows[i].memory, rows[i].size, RECORD_ALIGN);
        }
        litryn_vector_destroy(&m->rows);
        litryn_vector_destroy(&m->tallies);
        litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_line_chunk));
    }
}

static size_t round_up(size_t bytes)
{
    return (bytes + RECORD_ALIGN - 1) / RECORD_ALIGN * RECORD_ALIGN;
}

litryn_result litryn_line_directory_init(litryn_line_directory *d, litryn_allocator allocator,
                                         litryn_vector *const streams[STREAMS], bool keep)
{
    *d = (litryn_line_directory){.flat = !keep};
    for (size_t s = 0; s < STREAMS; ++s)
    {
        d->streams[s] = streams[s];
        d->size[s] = streams[s]->element_size;
    }
    if (!keep)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&d->pieces, allocator, sizeof(litryn_line_piece),
                           _Alignof(litryn_line_piece)));
    litryn_line_chunk *c;
    TRY(litryn_allocate(allocator, sizeof(*c), _Alignof(litryn_line_chunk), (void **)&c));
    *c = (litryn_line_chunk){.allocator = allocator, .references = 1};
    d->made = c;
    const line_tally none = {0};
    TRY(litryn_vector_init(&c->rows, allocator, sizeof(line_row), _Alignof(line_row)));
    TRY(litryn_vector_init(&c->tallies, allocator, sizeof(line_tally), _Alignof(line_tally)));
    return litryn_vector_append(&c->tallies, &none, 1);
}

void litryn_line_directory_destroy(litryn_line_directory *d)
{
    const litryn_line_piece *pieces = d->pieces.data;
    for (size_t i = 0; i < d->pieces.length; ++i)
    {
        chunk_release(pieces[i].chunk);
    }
    litryn_vector_destroy(&d->pieces);
    chunk_release(d->made);
    d->made = NULL;
}

/* The streams' records become the next row of the chunk made. */
static litryn_result row_store(litryn_line_directory *d)
{
    line_row row = {0};
    size_t bytes[STREAMS];
    for (size_t s = 0; s < STREAMS; ++s)
    {
        if (d->streams[s]->length > SIZE_MAX / 4 / d->size[s])
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bytes[s] = d->streams[s]->length * d->size[s];
        row.size += round_up(bytes[s]);
    }
    const litryn_allocator allocator = d->made->allocator;
    TRY(litryn_allocate(allocator, row.size, RECORD_ALIGN, &row.memory));
    unsigned char *to = row.memory;
    for (size_t s = 0; s < STREAMS; ++s)
    {
        if (bytes[s])
        {
            memcpy(to, d->streams[s]->data, bytes[s]);
        }
        row.records[s] = to;
        to += round_up(bytes[s]);
        litryn_vector_clear(d->streams[s]);
    }
    const litryn_result status = litryn_vector_append(&d->made->rows, &row, 1);
    if (status != LITRYN_OK)
    {
        litryn_deallocate(allocator, row.memory, row.size, RECORD_ALIGN);
    }
    return status;
}

/* Lines [line, end) of piece p's chunk, moved as it says, and their other records are the
 * directory's next: in its last piece where they go on there. */
static litryn_result piece_add(litryn_line_directory *d, litryn_line_piece p, size_t line,
                               size_t end)
{
    for (size_t s = 0; s < STREAMS; ++s)
    {
        p.first[s] = d->total[s];
        p.delta[s] = p.first[s] - records_before(p.chunk, s, line);
        p.end[s] = records_before(p.chunk, s, end) + p.delta[s];
    }
    litryn_line_piece *last =
        d->pieces.length ? (litryn_line_piece *)d->pieces.data + d->pieces.length - 1 : NULL;
    if (last && last->chunk == p.chunk && last->line == p.line && last->cluster == p.cluster &&
        last->fragment == p.fragment && !memcmp(last->delta, p.delta, sizeof(p.delta)))
    {
        memcpy(last->end, p.end, sizeof(p.end));
    }
    else
    {
        TRY(litryn_vector_append(&d->pieces, &p, 1));
        ++((litryn_line_chunk *)(void *)p.chunk)->references;
    }
    memcpy(d->total, p.end, sizeof(p.end));
    d->adjusted += tally_at(p.chunk, end)->adjusted - tally_at(p.chunk, line)->adjusted;
    d->overfull += tally_at(p.chunk, end)->overfull - tally_at(p.chunk, line)->overfull;
    return LITRYN_OK;
}

litryn_result litryn_line_directory_add(litryn_line_directory *d, size_t adjusted, bool overfull)
{
    if (d->flat)
    {
        for (size_t s = 0; s < STREAMS; ++s)
        {
            d->total[s] = d->streams[s]->length;
        }
        d->adjusted += adjusted;
        d->overfull += overfull;
        return LITRYN_OK;
    }
    const litryn_line_chunk *c = d->made;
    const size_t line = c->tallies.length - 1;
    const line_tally row = *tally_at(c, line / ROW * ROW);
    line_tally t = *tally_at(c, line);
    const size_t opportunities = d->streams[OPPORTUNITIES]->length;
    const size_t adjustments = d->streams[ADJUSTMENTS]->length;
    if (opportunities > UINT32_MAX - row.opportunities ||
        adjustments > UINT32_MAX - row.adjustments || adjusted > UINT32_MAX - t.adjusted)
    {
        return LITRYN_ERROR_LIMIT;
    }
    t.opportunities = row.opportunities + (litryn_u32)opportunities;
    t.adjustments = row.adjustments + (litryn_u32)adjustments;
    t.adjusted += (litryn_u32)adjusted;
    t.overfull += overfull;
    TRY(litryn_vector_append(&d->made->tallies, &t, 1));
    TRY(piece_add(d, (litryn_line_piece){.chunk = c}, line, line + 1));
    return d->streams[LINES]->length == ROW ? row_store(d) : LITRYN_OK;
}

/* The piece holding record i of a stream: the last one starting at or before it. */
static const litryn_line_piece *piece_at(const litryn_line_directory *d, size_t stream, size_t i)
{
    const litryn_line_piece *p = d->pieces.data;
    size_t lo = 0;
    size_t hi = d->pieces.length;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (p[mid].first[stream] <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return &p[lo];
}

litryn_result litryn_line_directory_take(litryn_line_directory *d,
                                         const litryn_line_directory *from, size_t earlier,
                                         size_t lines, const litryn_line_compose_shift *moved)
{
    const size_t end = earlier + lines;
    const size_t shift = d->total[LINES] - earlier; /* Modular. */
    const size_t held = d->pieces.length;
    size_t line = earlier;
    for (const litryn_line_piece *p = piece_at(from, LINES, line); line < end; ++p)
    {
        const size_t past = p->end[LINES] < end ? p->end[LINES] : end;
        const litryn_line_piece now = {.chunk = p->chunk,
                                       .line = p->line + shift,
                                       .cluster = p->cluster + moved->clusters,
                                       .fragment = p->fragment + moved->fragments};
        TRY(piece_add(d, now, line - p->delta[LINES], past - p->delta[LINES]));
        line = past;
    }
    d->taken += lines;
    d->ranges += d->pieces.length - held;
    return LITRYN_OK;
}

size_t litryn_line_directory_made(const litryn_line_directory *d, size_t line, size_t end)
{
    if (d->flat || line >= end)
    {
        return line < end ? line : end;
    }
    for (const litryn_line_piece *p = piece_at(d, LINES, line); line < end; ++p)
    {
        if (p->chunk == d->made)
        {
            return line;
        }
        line = p->end[LINES];
    }
    return end;
}

/* Every line is added or taken: nothing of the build stays but its rows. */
static litryn_result close(litryn_line_directory *d)
{
    TRY(d->streams[LINES]->length ? row_store(d) : LITRYN_OK);
    TRY(litryn_vector_shrink_exact(&d->made->rows));
    TRY(litryn_vector_shrink_exact(&d->made->tallies));
    for (size_t s = 0; s < STREAMS; ++s)
    {
        litryn_vector_destroy(d->streams[s]);
    }
    return LITRYN_OK;
}

litryn_result litryn_line_directory_build(litryn_line_directory *d, size_t lines,
                                          const litryn_line_reuse *u, litryn_line_make_fn make,
                                          void *user)
{
    for (size_t t = 0; t <= u->take_count; ++t)
    {
        const litryn_line_compose_take *x = t < u->take_count ? &u->takes[t] : NULL;
        const size_t end = x ? x->line : lines;
        for (size_t line; (line = d->total[LINES]) < end;)
        {
            TRY(make(user, line));
            if (d->total[LINES] == line)
            {
                return LITRYN_OK;
            }
        }
        if (x)
        {
            const litryn_line_compose_shift moved = litryn_line_compose_moved(u->now, u->then, x);
            TRY(litryn_line_directory_take(d, u->from, x->earlier_line, x->lines, &moved));
        }
    }
    return d->flat ? LITRYN_OK : close(d);
}

/* The row of a chunk holding its record i of a stream: the last one starting at or before it. */
static size_t row_at(const litryn_line_chunk *c, size_t stream, size_t i)
{
    size_t lo = 0;
    size_t hi = c->rows.length;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (records_before(c, stream, mid * ROW) <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

static size_t within(size_t i, size_t least, size_t most)
{
    return i < least ? least : i > most ? most : i;
}

void litryn_line_record_seek(const litryn_line_directory *d, litryn_line_record_reader *r,
                             litryn_line_stream stream, size_t i)
{
    *r = (litryn_line_record_reader){0};
    if (d->flat)
    {
        for (size_t s = 0; s < STREAMS; ++s)
        {
            r->end[s] = d->total[s];
            r->records[s] = d->streams[s]->data;
        }
        return;
    }
    const litryn_line_piece *p = piece_at(d, stream, i);
    const litryn_line_chunk *c = p->chunk;
    const size_t k = row_at(c, stream, i - p->delta[stream]);
    const line_row *row = (const line_row *)c->rows.data + k;
    const size_t line = k * ROW;
    const size_t past = c->tallies.length - 1 - line < ROW ? c->tallies.length - 1 : line + ROW;
    for (size_t s = 0; s < STREAMS; ++s)
    {
        /* What the row and the piece both have, as the chunk numbers it. */
        const size_t start = records_before(c, s, line);
        const size_t end = records_before(c, s, past);
        const size_t first = within(p->first[s] - p->delta[s], start, end);
        r->first[s] = first + p->delta[s];
        r->end[s] = within(p->end[s] - p->delta[s], first, end) + p->delta[s];
        r->records[s] = (const unsigned char *)row->records[s] + (first - start) * d->size[s];
    }
    r->line = p->line;
    r->opportunity = records_before(c, OPPORTUNITIES, line) + p->delta[OPPORTUNITIES];
    r->adjustment = records_before(c, ADJUSTMENTS, line) + p->delta[ADJUSTMENTS];
    r->cluster = p->cluster;
    r->fragment = p->fragment;
}
