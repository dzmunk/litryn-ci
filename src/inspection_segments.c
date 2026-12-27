#include "inspection_capture_internal.h"
#include <stdint.h>
#include <stdlib.h>

litryn_result litryn_capture_append(capture *b, litryn_vector *v, const void *p, size_t n)
{
    if (n > b->limits.records - v->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t required = v->length + n;
    if (required > v->capacity)
    {
        /* Reserve exact bounded growth; account old and new capacities together. */
        size_t cap = v->capacity ? v->capacity : 8;
        while (cap < required)
        {
            if (cap > SIZE_MAX / 2)
            {
                return LITRYN_ERROR_LIMIT;
            }
            cap *= 2;
        }
        if (b->storage > b->limits.storage_bytes ||
            cap > (b->limits.storage_bytes - b->storage) / v->element_size)
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t old = v->capacity * v->element_size;
        TRY(litryn_vector_reserve(v, cap));
        b->storage += v->capacity * v->element_size - old;
    }
    return litryn_vector_append(v, p, n);
}

/* A region of the page being built, after those staged. */
litryn_result litryn_capture_stage(capture *b, const litryn_inspection_region *r)
{
    if (r->cluster != SIZE_MAX && (b->staged_cluster == SIZE_MAX || r->cluster > b->staged_cluster))
    {
        b->staged_cluster = r->cluster;
    }
    return litryn_capture_append(b, &b->regions, r, 1);
}

/* Stage a placement and its source together. The previous inspection
 * holds its chunks until assembly. */
static litryn_result place(capture *b, const litryn_inspection_segment *g,
                           const litryn_native_inspection *source, size_t from)
{
    TRY(litryn_vector_append(&b->segments, g, 1));
    TRY(litryn_vector_append(&b->sources, &source, 1));
    TRY(litryn_vector_append(&b->from, &from, 1));
    b->region_base += g->region_count;
    b->contributor_base += g->contributor_count;
    return LITRYN_OK;
}

/* The pending run of moved lines' regions placed as its own segment. */
static litryn_inspection_segment run_segment(const capture *b)
{
    litryn_inspection_segment g =
        litryn_inspection_segment_range(&b->run_source, b->run_first, b->run_end);
    g.page = b->run_page;
    g.line = b->run_source.line + b->run_line;
    g.cluster = b->run_source.cluster + b->run_cluster;
    g.component = b->run_source.component + b->run_component;
    g.target = b->run_source.target + b->run_target;
    g.x = b->run_source.x + b->run_x;
    g.y = b->run_source.y + b->run_y;
    return g;
}

/* Segment g's lines, copied after the regions staged, keep their names. */
static litryn_result keep_names(capture *b, const litryn_inspection_segment *g)
{
    const size_t staged = b->regions.length;
    litryn_inspection_line_run line;
    for (size_t at = 0; litryn_inspection_segment_line_run(g, at, &line); at = line.end)
    {
        const litryn_record_kept kept = {staged + at, staged + line.end, line.name};
        TRY(litryn_capture_append(b, &b->kept, &kept, 1));
    }
    return LITRYN_OK;
}

static litryn_result copy(capture *b, litryn_inspection_segment g, size_t first)
{
    b->copied_regions += g.region_count;
    TRY(keep_names(b, &g));
    /* Copied: each region as the placed segment reads it, its contributors numbered anew. */
    g.first_contributor = 0;
    for (size_t k = 0; k < g.contributor_count; ++k)
    {
        const size_t value = g.component + g.contributors[k];
        TRY(litryn_capture_append(b, &b->contributors, &value, 1));
    }
    for (size_t i = 0; i < g.region_count; ++i)
    {
        litryn_inspection_region r = litryn_inspection_segment_region(&g, i);
        r.first_contributor = narrow(b, first + r.first_contributor);
        TRY(litryn_capture_stage(b, &r));
    }
    return LITRYN_OK;
}

/* Place every shareable range now. Which short ranges would keep a
 * large allocation alive alone is known only after the last placement. */
litryn_result litryn_capture_emit_run(capture *b)
{
    if (!b->pending)
    {
        return LITRYN_OK;
    }
    b->pending = false;
    litryn_inspection_segment g = run_segment(b);
    if (!g.chunk)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->share && !b->regions.length)
    {
        const size_t whole = litryn_inspection_chunk_regions(g.chunk);
        if (b->run_lines < 4 && g.region_count < whole / 4 + (whole % 4 != 0))
        {
            TRY(litryn_capture_append(b, &b->small, &b->segments.length, 1));
        }
        (void)narrow(b, (size_t)g.line + g.extent.max_line);
        (void)narrow(b, b->contributor_base + g.contributor_count);
        g.first_region = b->region_base;
        g.first_contributor = b->contributor_base;
        return place(b, &g, b->run_inspection, b->run_from);
    }
    b->staged_flow = b->run_flow;
    return copy(b, g, b->contributor_base + b->contributors.length);
}

static litryn_result pack(capture *b, size_t region, size_t first, litryn_inspection_segment *g)
{
    if (b->too_wide)
    {
        return LITRYN_ERROR_LIMIT; /* Its numbers did not fit their width: no chunk of them. */
    }
    TRY(litryn_inspection_chunk_build(b->records.allocator, b->regions.data, b->regions.length,
                                      b->contributors.data, first, g));
    g->first_region = region;
    litryn_result s =
        litryn_inspection_chunk_number(g->chunk, b->records.ids, b->kept.data, b->kept.length);
    s = s == LITRYN_OK ? litryn_vector_append(&b->built, &g->chunk, 1) : s;
    if (s != LITRYN_OK)
    {
        litryn_inspection_chunk_release(g->chunk);
        return s;
    }
    b->regions.length = b->contributors.length = b->kept.length = 0;
    b->staged_cluster = SIZE_MAX;
    return LITRYN_OK;
}

/* Chunk addresses are live for this capture only. Sorting the membership
 * index never changes segment order or identifies an edit or a record. */
static int by_chunk(const void *a, const void *b)
{
    const uintptr_t x = (uintptr_t)*(const litryn_inspection_chunk *const *)a;
    const uintptr_t y = (uintptr_t)*(const litryn_inspection_chunk *const *)b;
    return (x > y) - (x < y);
}

/* Index the chunks retained for a whole page, four or more
 * lines, or at least a quarter of the chunk. A short range from one of
 * them shares storage at no extra retention cost, in either direction.
 * Each placement has already passed its own line and extent checks. */
litryn_result litryn_capture_compact(capture *b)
{
    if (!b->small.length)
    {
        return LITRYN_OK;
    }
    litryn_inspection_segment *segments = b->segments.data;
    size_t *from = b->from.data;
    const size_t *small = b->small.data;
    size_t k = 0;
    for (size_t i = 0; i < b->from.length; ++i)
    {
        if (k < b->small.length && i == small[k])
        {
            ++k;
        }
        else if (from[i] != SIZE_MAX)
        {
            TRY(litryn_capture_append(b, &b->retained, &segments[i].chunk, 1));
        }
    }
    const size_t count = b->retained.length;
    if (count > 1)
    {
        qsort(b->retained.data, count, sizeof(const litryn_inspection_chunk *), by_chunk);
    }
    const litryn_native_inspection **sources = b->sources.data;
    for (size_t j = 0; j < b->small.length; ++j)
    {
        const size_t i = small[j];
        if (!count || !bsearch(&segments[i].chunk, b->retained.data, count,
                               sizeof(const litryn_inspection_chunk *), by_chunk))
        {
            litryn_inspection_segment *g = &segments[i];
            TRY(copy(b, *g, g->first_contributor));
            TRY(pack(b, g->first_region, g->first_contributor, g));
            sources[i] = NULL;
            from[i] = SIZE_MAX;
        }
    }
    return LITRYN_OK;
}

/* The regions staged as a chunk: its records leave the capture's vectors. */
litryn_result litryn_capture_flush(capture *b)
{
    if (b->pending && b->regions.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A run waits only behind a flushed page. */
    }
    TRY(litryn_capture_emit_run(b));
    if (!b->regions.length)
    {
        return LITRYN_OK;
    }
    litryn_inspection_segment g;
    TRY(pack(b, b->region_base, b->contributor_base, &g));
    return place(b, &g, NULL, SIZE_MAX);
}

/* Segment g (segment `from` of the last inspection) placed on page p: every number moved by the
 * differences of the two pages' first lines and clusters and the given component and target
 * differences. Shared when chunks are (its chunk referenced, unread), else copied into a chunk of
 * this capture. Its extent is checked against the two pages it maps between, as each region would
 * be. */
litryn_result litryn_capture_pass_segment(capture *b, const litryn_inspection_reuse *u,
                                          const litryn_inspection_segment *g, size_t from, size_t p,
                                          const litryn_glyph_geometry_page *was,
                                          const litryn_glyph_geometry_page *now, size_t components,
                                          size_t targets)
{
    const litryn_inspection_chunk_extent e = g->extent;
    if (b->share)
    {
        TRY(charge(b));
        const size_t line = g->line + e.min_line;
        if (line < was->first_line || line - was->first_line >= now->line_count ||
            (size_t)e.max_line - e.min_line >= now->line_count - (line - was->first_line) ||
            (e.has_clusters &&
             (g->cluster + e.first_cluster < was->first_cluster ||
              g->cluster + e.last_cluster - was->first_cluster >= now->cluster_count)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        (void)narrow(b, (size_t)g->line + e.max_line - was->first_line + now->first_line);
        (void)narrow(b, b->contributor_base + b->contributors.length + g->contributor_count);
    }
    for (size_t i = 0; !b->share && i < g->region_count; ++i)
    {
        TRY(charge(b));
        const litryn_inspection_region r = litryn_inspection_segment_region(g, i);
        if (r.line < was->first_line || r.line - was->first_line >= now->line_count ||
            (r.cluster != SIZE_MAX && (r.cluster < was->first_cluster ||
                                       r.cluster - was->first_cluster >= now->cluster_count)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The numbers the shared region now stands for keep the regions' 32-bit width. */
        (void)narrow(b, (size_t)r.line - was->first_line + now->first_line);
        (void)narrow(b, (size_t)r.first_contributor - g->first_contributor + b->contributor_base +
                            b->contributors.length + r.contributor_count);
    }
    TRY(litryn_capture_flush(b));
    if (!b->share)
    {
        b->copied_regions += g->region_count;
        /* No allocator outlives both captures: the page's records again, rebased, in a chunk of
         * this capture. */
        for (size_t k = 0; k < g->contributor_count; ++k)
        {
            const size_t value = g->component + g->contributors[k] + components;
            TRY(litryn_capture_append(b, &b->contributors, &value, 1));
        }
        for (size_t i = 0; i < g->region_count; ++i)
        {
            litryn_inspection_region r = litryn_inspection_segment_region(g, i);
            r.page = narrow(b, p);
            r.line = narrow(b, (size_t)r.line - was->first_line + now->first_line);
            if (r.cluster != SIZE_MAX)
            {
                r.cluster = r.cluster - was->first_cluster + now->first_cluster;
            }
            if (r.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
            {
                r.edit_target += targets;
            }
            r.first_contributor =
                narrow(b, (size_t)r.first_contributor - g->first_contributor + b->contributor_base);
            TRY(litryn_capture_stage(b, &r));
        }
        return litryn_capture_flush(b);
    }
    litryn_inspection_segment shared = *g;
    shared.page = p;
    shared.first_region = b->region_base;
    shared.first_contributor = b->contributor_base;
    /* Unsigned wraparound is defined; a base no record uses (no cluster on the page, say) may
     * wrap, every base a record uses lands on that record's new number. */
    shared.line = g->line - was->first_line + now->first_line;
    shared.cluster = g->cluster - was->first_cluster + now->first_cluster;
    shared.component = g->component + components;
    shared.target = g->target + targets;
    (void)narrow(b, p);
    return place(b, &shared, u->inspection, from);
}
