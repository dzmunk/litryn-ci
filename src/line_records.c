#include "line_records.h"
#include <stdint.h>
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Pooled storage of a chunk: each paragraph's lines, opportunities and adjustments contiguous in
 * one block, which never moves, so growing copies no record. */
typedef struct chunk_block
{
    _Alignas(8) struct chunk_block *next;
    size_t size, used; /* Bytes of the block after its header. */
} chunk_block;

enum
{
    RECORD_ALIGN = 8,
    FIRST_BLOCK = 2048
};

void litryn_line_chunk_release(const litryn_line_chunk *c)
{
    litryn_line_chunk *m = (litryn_line_chunk *)(void *)c;
    if (m && !--m->references)
    {
        for (chunk_block *k = m->blocks; k;)
        {
            chunk_block *next = k->next;
            litryn_deallocate(m->allocator, k, sizeof(*k) + k->size, _Alignof(chunk_block));
            k = next;
        }
        litryn_vector_destroy(&m->segments);
        litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_line_chunk));
    }
}

static size_t round_up(size_t n)
{
    return (n + RECORD_ALIGN - 1) / RECORD_ALIGN * RECORD_ALIGN;
}

litryn_result litryn_line_directory_init(litryn_line_directory *d, litryn_allocator allocator,
                                         size_t block_size, litryn_line_chunk **out)
{
    *out = NULL;
    if (!block_size)
    {
        d->flat = true;
        return litryn_vector_init(&d->segments, allocator, sizeof(litryn_line_segment),
                                  _Alignof(litryn_line_segment));
    }
    TRY(litryn_vector_init(&d->pieces, allocator, sizeof(litryn_line_piece),
                           _Alignof(litryn_line_piece)));
    litryn_line_chunk *chunk;
    TRY(litryn_allocate(allocator, sizeof(*chunk), _Alignof(litryn_line_chunk), (void **)&chunk));
    *chunk = (litryn_line_chunk){.allocator = allocator, .references = 1, .block_size = block_size};
    *out = chunk;
    return litryn_vector_init(&chunk->segments, allocator, sizeof(litryn_line_segment),
                              _Alignof(litryn_line_segment));
}

void litryn_line_directory_destroy(litryn_line_directory *d)
{
    const litryn_line_piece *pieces = d->pieces.data;
    for (size_t i = 0; i < d->pieces.length; ++i)
    {
        litryn_line_chunk_release(pieces[i].chunk);
    }
    litryn_vector_destroy(&d->pieces);
    litryn_vector_destroy(&d->segments);
}

/* One paragraph's three immutable streams in one allocation. All three are
 * copied before the scratch vectors can be reused. */
litryn_result litryn_line_chunk_add(litryn_line_directory *d, litryn_line_chunk *c,
                                    const litryn_vector *lines, const litryn_vector *opportunities,
                                    const litryn_vector *adjustments, litryn_line_segment *g)
{
    const litryn_vector *stream[] = {lines, opportunities, adjustments};
    size_t bytes[3];
    size_t need = 0;
    for (size_t i = 0; i < 3; ++i)
    {
        if (stream[i]->alignment > RECORD_ALIGN ||
            stream[i]->length > SIZE_MAX / 4 / stream[i]->element_size)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bytes[i] = stream[i]->length * stream[i]->element_size;
        need += round_up(bytes[i]);
    }
    chunk_block *k = c->blocks;
    if (!k || k->size - k->used < need)
    {
        /* The first block holds a line or two and each later one is twice the last, up to the
         * chunk's block size: a page's header keeps no block made for a chapter. */
        const size_t next = !k                        ? FIRST_BLOCK
                            : k->size < c->block_size ? 2 * k->size
                                                      : c->block_size;
        const size_t least = next < c->block_size ? next : c->block_size;
        const size_t size = need > least ? need : least;
        if (size > SIZE_MAX - sizeof(*k))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(litryn_allocate(c->allocator, sizeof(*k) + size, _Alignof(chunk_block), (void **)&k));
        *k = (chunk_block){.next = c->blocks, .size = size};
        c->blocks = k;
    }
    const void **dest[] = {&g->lines, &g->opportunities, &g->adjustments};
    for (size_t i = 0; i < 3; ++i)
    {
        unsigned char *at = (unsigned char *)(k + 1) + k->used;
        if (bytes[i])
        {
            memcpy(at, stream[i]->data, bytes[i]);
        }
        *dest[i] = at;
        k->used += round_up(bytes[i]);
    }
    g->chunk = c;
    g->adjusted_before = c->adjusted;
    g->overfull_before = c->overfull;
    c->adjusted += g->adjusted;
    c->overfull += g->overfull_lines;
    const size_t from = c->segments.length;
    TRY(litryn_vector_append(&c->segments, g, 1));
    return litryn_line_piece_append(d, (litryn_line_piece){.chunk = c, .from = from, .count = 1});
}

const litryn_line_piece *litryn_line_piece_at(const litryn_line_directory *r, size_t i)
{
    const litryn_line_piece *g = r->pieces.data;
    size_t lo = 0;
    size_t hi = r->pieces.length;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (g[mid].first <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return &g[lo];
}

litryn_line_segment litryn_line_piece_read(const litryn_line_piece *p, size_t i)
{
    const litryn_line_segment *rows = p->chunk->segments.data;
    litryn_line_segment g = rows[p->from + i - p->first];
    g.paragraph += p->paragraph;
    g.first_line += p->line;
    g.first_opportunity += p->opportunity;
    g.first_adjustment += p->adjustment;
    g.line_delta += p->line;
    g.opportunity_delta += p->opportunity;
    g.adjustment_delta += p->adjustment;
    if (g.first_cluster != SIZE_MAX)
    {
        g.first_cluster += p->cluster;
        g.cluster_delta += p->cluster;
    }
    if (g.first_fragment != SIZE_MAX)
    {
        g.first_fragment += p->fragment;
        g.fragment_delta += p->fragment;
    }
    return g;
}

litryn_result litryn_line_piece_append(litryn_line_directory *r, litryn_line_piece p)
{
    const litryn_line_segment *rows = p.chunk->segments.data;
    const litryn_line_segment *first = &rows[p.from];
    const litryn_line_segment *last = &rows[p.from + p.count - 1];
    litryn_line_piece *prior =
        r->pieces.length ? (litryn_line_piece *)r->pieces.data + r->pieces.length - 1 : NULL;
    p.first = r->segment_count;
    if (prior && prior->chunk == p.chunk && prior->from + prior->count == p.from &&
        prior->paragraph == p.paragraph && prior->line == p.line &&
        prior->opportunity == p.opportunity && prior->adjustment == p.adjustment &&
        prior->cluster == p.cluster && prior->fragment == p.fragment &&
        first[-1].paragraph + 1 == first->paragraph && first[-1].flags == first->flags &&
        first[-1].first_line + first[-1].line_count == first->first_line &&
        first[-1].first_opportunity + first[-1].opportunity_count == first->first_opportunity &&
        first[-1].first_adjustment + first[-1].adjustment_count == first->first_adjustment)
    {
        prior->count += p.count;
    }
    else
    {
        const litryn_result status = litryn_vector_append(&r->pieces, &p, 1);
        if (status != LITRYN_OK)
        {
            return status;
        }
        ++((litryn_line_chunk *)(void *)p.chunk)->references;
    }
    r->adjusted += last->adjusted_before + last->adjusted - first->adjusted_before;
    r->overfull += last->overfull_before + last->overfull_lines - first->overfull_before;
    r->segment_count += p.count;
    return LITRYN_OK;
}

litryn_line_segment litryn_line_segment_at(const litryn_line_directory *d, size_t i)
{
    if (d->flat)
    {
        const litryn_line_segment *rows = d->segments.data;
        return d->segment_count == 1 ? d->one : rows[i];
    }
    return litryn_line_piece_read(litryn_line_piece_at(d, i), i);
}

static size_t base_of(const litryn_line_segment *g, unsigned kind)
{
    return kind == 0 ? g->first_line : kind == 1 ? g->first_opportunity : g->first_adjustment;
}

static size_t movement(const litryn_line_piece *p, unsigned kind)
{
    return !p ? 0 : kind == 0 ? p->line : kind == 1 ? p->opportunity : p->adjustment;
}

/* Seek directly in the raw rows. A result can contain several slices
 * from the same chunk with different movement. Never read past a slice
 * on the sequential path, even when the next raw row has the right base. */
const litryn_line_segment *litryn_line_record_seek(const litryn_line_directory *d,
                                                   litryn_line_record_reader *r, unsigned kind,
                                                   size_t i)
{
    if (d->flat && d->segment_count == 1)
    {
        return &d->one;
    }
    if (r->row)
    {
        const size_t raw = i - movement(r->piece, kind);
        const litryn_line_segment *g = r->row;
        for (size_t n = 0; n < 2 && g != r->end; ++n, ++g)
        {
            const size_t count = kind == 0   ? g->line_count
                                 : kind == 1 ? g->opportunity_count
                                             : g->adjustment_count;
            if (raw - base_of(g, kind) < count)
            {
                r->row = g;
                return g;
            }
        }
    }
    const litryn_line_segment *rows = d->segments.data;
    size_t count = d->segment_count;
    if (!d->flat)
    {
        const litryn_line_piece *pieces = d->pieces.data;
        size_t lo = 0;
        size_t hi = d->pieces.length;
        while (hi - lo > 1)
        {
            const size_t mid = lo + (hi - lo) / 2;
            const litryn_line_piece *p = &pieces[mid];
            const litryn_line_segment *base = p->chunk->segments.data;
            if (base_of(&base[p->from], kind) + movement(p, kind) <= i)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        r->piece = &pieces[lo];
        rows = (const litryn_line_segment *)r->piece->chunk->segments.data + r->piece->from;
        count = r->piece->count;
        i -= movement(r->piece, kind);
    }
    r->end = rows + count;
    size_t lo = 0;
    size_t hi = count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (base_of(&rows[mid], kind) <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    r->row = &rows[lo];
    return r->row;
}
