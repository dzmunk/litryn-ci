#include "native_edit_sources.h"

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* One allocation: this header, then the stops. */
struct litryn_native_edit_source_chunk
{
    litryn_allocator allocator;
    size_t references, bytes, count;
};

#define SOURCE_HEAD \
    ((sizeof(litryn_native_edit_source_chunk) + _Alignof(litryn_native_edit_source) - 1) / \
     _Alignof(litryn_native_edit_source) * _Alignof(litryn_native_edit_source))

static void source_chunk_release(const litryn_native_edit_source_chunk *c)
{
    if (c)
    {
        /* Only the count changes after a chunk is built; the stops never do. */
        litryn_native_edit_source_chunk *m = (litryn_native_edit_source_chunk *)(void *)c;
        if (!--m->references)
        {
            litryn_deallocate(m->allocator, m, m->bytes, _Alignof(litryn_native_edit_source_chunk));
        }
    }
}

/* Stops [0, n) as a new chunk with one reference, placed as segment *out (its first left to the
 * caller): positions relative to the smallest, the segment's base. */
static litryn_result source_chunk_make(litryn_allocator a, const litryn_native_edit_source *stops,
                                       size_t n, litryn_native_edit_source_segment *out)
{
    if (n > (SIZE_MAX - SOURCE_HEAD) / sizeof(litryn_native_edit_source))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t bytes = SOURCE_HEAD + n * sizeof(litryn_native_edit_source);
    litryn_native_edit_source_chunk *c = NULL;
    TRY(litryn_allocate(a, bytes, _Alignof(litryn_native_edit_source_chunk), (void **)&c));
    *c = (litryn_native_edit_source_chunk){
        .allocator = a, .references = 1, .bytes = bytes, .count = n};
    litryn_native_edit_source *kept =
        (litryn_native_edit_source *)(void *)((unsigned char *)c + SOURCE_HEAD);
    size_t base = SIZE_MAX;
    for (size_t i = 0; i < n; ++i)
    {
        base = stops[i].position < base ? stops[i].position : base;
    }
    base = base == SIZE_MAX ? 0 : base;
    size_t reach = 0;
    for (size_t i = 0; i < n; ++i)
    {
        if (stops[i].position != SIZE_MAX && stops[i].position - base > reach)
        {
            reach = stops[i].position - base;
        }
        kept[i] = (litryn_native_edit_source){
            stops[i].position == SIZE_MAX ? SIZE_MAX : stops[i].position - base, stops[i].affinity};
    }
    *out = (litryn_native_edit_source_segment){
        .chunk = c, .stops = kept, .count = n, .base = base, .reach = reach};
    return LITRYN_OK;
}

void litryn_native_edit_sources_release(litryn_vector *segments)
{
    const litryn_native_edit_source_segment *g = segments->data;
    for (size_t k = 0; k < segments->length; ++k)
    {
        source_chunk_release(g[k].chunk);
    }
    litryn_vector_destroy(segments);
}

/* A reused line keeps the bounds of its old page, so the end of the next
 * segment can be smaller. Keep both searches monotone even for overlapping,
 * repeated or reordered text. A wrapping interval can reach either extreme. */
static size_t index_sources(litryn_native_edit_capture *v)
{
    size_t bytes = v->source_segments.capacity * sizeof(litryn_native_edit_source_segment);
    litryn_native_edit_source_segment *g = v->source_segments.data;
    size_t start = SIZE_MAX;
    for (size_t k = v->source_segments.length; k > 0;)
    {
        --k;
        const size_t lo = g[k].reach > SIZE_MAX - g[k].base ? 0 : g[k].base;
        start = lo < start ? lo : start;
        g[k].suffix_start = start;
        bytes += SOURCE_HEAD + g[k].count * sizeof(litryn_native_edit_source);
    }
    return bytes;
}

/* Whether a placed slice goes on where the last segment ends, in the same chunk and moved alike: it
 * is then that segment's. */
static bool join_segment(litryn_native_source_builder *b,
                         const litryn_native_edit_source_segment *placed)
{
    litryn_native_edit_source_segment *g = b->segments.data;
    litryn_native_edit_source_segment *last =
        b->segments.length ? &g[b->segments.length - 1] : NULL;
    if (!last || last->chunk != placed->chunk || last->base != placed->base ||
        last->stops + last->count != placed->stops)
    {
        return false;
    }
    last->count += placed->count;
    return true;
}

/* Place a segment in the builder's reserved storage. */
static litryn_result append_segment(litryn_native_source_builder *b,
                                    litryn_native_edit_source_segment placed)
{
    const litryn_native_edit_source_segment *g = b->segments.data;
    const size_t prior = b->segments.length ? g[b->segments.length - 1].prefix_end : 0;
    const size_t hi = litryn_stage_sum(placed.base, placed.reach);
    placed.prefix_end = hi > prior ? hi : prior;
    return litryn_vector_append(&b->segments, &placed, 1);
}

litryn_result litryn_native_source_init(litryn_native_source_builder *b, litryn_allocator a,
                                        litryn_allocator records)
{
    *b = (litryn_native_source_builder){.chunks = litryn_allocator_is_valid(records) ? records : a};
    TRY(litryn_vector_init(&b->staged, a, sizeof(litryn_native_edit_source),
                           _Alignof(litryn_native_edit_source)));
    return litryn_vector_init(&b->segments, a, sizeof(litryn_native_edit_source_segment),
                              _Alignof(litryn_native_edit_source_segment));
}

/* Ends the staged run, if it has stops, as a new chunk's segment. */
litryn_result litryn_native_source_cut(litryn_native_source_builder *b)
{
    if (!b->staged.length)
    {
        return LITRYN_OK;
    }
    litryn_native_edit_source_segment made;
    TRY(litryn_vector_reserve(&b->segments, b->segments.length + 1));
    TRY(source_chunk_make(b->chunks, b->staged.data, b->staged.length, &made));
    made.first = b->stops;
    TRY(append_segment(b, made)); /* Reserved: cannot fail. */
    b->stops += b->staged.length;
    b->staged.length = 0;
    return LITRYN_OK;
}

/* Stops [first, first + count) of the last capture, its positions moved by delta: the parts of
 * its segments that cover the range placed (each chunk referenced once more), when they all are
 * in `share`; else its stops staged. */
litryn_result litryn_native_source_pass(litryn_native_source_builder *b,
                                        const litryn_native_edit_capture *was, size_t first,
                                        size_t count, size_t delta, litryn_allocator share)
{
    TRY(litryn_native_source_cut(b));
    const litryn_native_edit_source_segment *g = was->source_segments.data;
    const size_t n = was->source_segments.length;
    /* The segment holding stop `first`: the last starting at or before it. */
    size_t lo = 0;
    size_t hi = n;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (g[mid].first <= first)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const size_t start = lo ? lo - 1 : 0;
    size_t end = start;
    size_t covered = 0;
    while (litryn_allocator_is_valid(share) && end < n && covered < count &&
           g[end].first <= first + covered && first + covered - g[end].first < g[end].count &&
           litryn_capture_same_allocator(g[end].chunk->allocator, share))
    {
        const size_t at = first + covered - g[end].first;
        const size_t part =
            g[end].count - at < count - covered ? g[end].count - at : count - covered;
        covered += part;
        ++end;
    }
    if (covered == count && count)
    {
        TRY(litryn_vector_reserve(&b->segments, b->segments.length + (end - start)));
        covered = 0;
        for (size_t k = start; k < end; ++k)
        {
            const size_t at = first + covered - g[k].first;
            const size_t part =
                g[k].count - at < count - covered ? g[k].count - at : count - covered;
            /* Modular: the base moves by delta, every position it places with it. */
            const litryn_native_edit_source_segment placed = {.chunk = g[k].chunk,
                                                              .stops = g[k].stops + at,
                                                              .first = b->stops,
                                                              .count = part,
                                                              .base = g[k].base + delta,
                                                              .reach = g[k].reach};
            if (!join_segment(b, &placed))
            {
                TRY(append_segment(b, placed)); /* Reserved. */
                ++((litryn_native_edit_source_chunk *)(void *)g[k].chunk)->references;
                ++b->kept;
            }
            b->stops += part;
            covered += part;
        }
        return LITRYN_OK;
    }
    litryn_native_edit_source_reader r = {.capture = was};
    for (size_t i = 0; i < count; ++i)
    {
        litryn_native_edit_source s;
        TRY(litryn_native_edit_source_read(&r, first + i, &s));
        if (s.position != SIZE_MAX)
        {
            s.position += delta;
        }
        TRY(litryn_vector_append(&b->staged, &s, 1));
    }
    return LITRYN_OK;
}

/* The capture's segments, the last line's cut. On failure every chunk the builder holds is
 * released by litryn_native_source_destroy. */
litryn_result litryn_native_source_finish(litryn_native_source_builder *b,
                                          litryn_native_edit_capture *v)
{
    const litryn_result r = litryn_native_source_cut(b);
    if (r == LITRYN_OK)
    {
        v->source_segments = b->segments;
        v->stop_count = b->stops;
        v->sources_kept = b->kept;
        v->storage_bytes = index_sources(v);
        b->segments = (litryn_vector){0};
    }
    return r;
}

/* Releases what the builder holds (after litryn_native_source_finish, nothing). */
void litryn_native_source_destroy(litryn_native_source_builder *b)
{
    litryn_native_edit_sources_release(&b->segments);
    litryn_vector_destroy(&b->staged);
}

/* Closed source interval. A full walk reads every source without consulting bounds. */
litryn_native_stop_cursor litryn_native_stops_in(const litryn_native_stop_search *q, size_t from,
                                                 size_t to)
{
    const litryn_native_edit_capture *v = q->capture;
    litryn_native_stop_cursor c = {
        .reader = {.capture = v}, .work = q->work, .from = from, .to = to};
    if (q->full)
    {
        c.end = v->stop_count;
        c.segment = v->source_segments.length;
    }
    else
    {
        const litryn_native_edit_source_segment *g = v->source_segments.data;
        size_t hi = v->source_segments.length;
        while (c.segment < hi)
        {
            const size_t mid = c.segment + (hi - c.segment) / 2;
            if (c.work)
            {
                ++c.work->relocation_segments;
            }
            if (g[mid].prefix_end < from)
            {
                c.segment = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
    }
    return c;
}

/* Return the next source in capture order. The base of a slice can move through zero.
 * Subtraction from that base tests the modular interval without adding its length. */
bool litryn_native_stop_next(litryn_native_stop_cursor *c, litryn_result *status, size_t *stop,
                             litryn_native_edit_source *source)
{
    const litryn_native_edit_capture *v = c->reader.capture;
    const litryn_native_edit_source_segment *g = v->source_segments.data;
    while (*status == LITRYN_OK)
    {
        if (c->next < c->end)
        {
            if (c->work)
            {
                ++c->work->relocation_stops;
            }
            *stop = c->next++;
            *status = litryn_native_edit_source_read(&c->reader, *stop, source);
            if (*status == LITRYN_OK && source->position != SIZE_MAX &&
                source->position >= c->from && source->position <= c->to)
            {
                return true;
            }
            continue;
        }
        if (c->segment == v->source_segments.length)
        {
            break;
        }
        const size_t k = c->segment++;
        if (c->work)
        {
            ++c->work->relocation_segments;
        }
        if (g[k].suffix_start > c->to)
        {
            break;
        }
        /* Intersecting intervals contain at least one of the two starts. */
        if (c->from - g[k].base <= g[k].reach || (g[k].base >= c->from && g[k].base <= c->to))
        {
            c->reader.segment = k;
            c->next = g[k].first;
            c->end = c->next + g[k].count;
        }
    }
    return false;
}
