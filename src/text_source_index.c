#include "text_flow.h"
#include <string.h>

struct litryn_text_source_index
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector places, suppliers;
    /* Two sorted ranges sharing one allocation. Marker starts name paragraphs directly.
     * Written spans follow, with parent indices relative to their own range. */
    litryn_vector spans;
    size_t marker_count;
    bool nested;
};

/* The document bytes the written mappings of the chunk at `place` span (litryn_text_source_span),
 * false where it has none. Its reaches are known. */
static bool chunk_span(const litryn_text_supplier *suppliers, const litryn_text_chunk_place *place,
                       size_t *start, size_t *end)
{
    const litryn_text_chunk *c = place->chunk;
    *start = SIZE_MAX;
    *end = 0;
    for (size_t k = 0; k < c->supplier_count; ++k)
    {
        const litryn_text_chunk_reach *r = &c->reaches[k];
        if (r->start == INT64_MAX)
        {
            continue; /* Nothing written. */
        }
        /* Offsets from the base, modular as the mappings' are. */
        const size_t base = suppliers[place->supplier + k].origin_base;
        const size_t from = base + (size_t)r->start;
        const size_t to = base + (size_t)r->written_end;
        *start = from < *start ? from : *start;
        *end = to > *end ? to : *end;
    }
    return *start != SIZE_MAX;
}

/* Whether span a comes before span b: by start, the larger first, then by chunk. */
static bool span_before(const litryn_text_source_span *a, const litryn_text_source_span *b)
{
    return a->start != b->start ? a->start < b->start
           : a->end != b->end   ? a->end > b->end
                                : a->chunk < b->chunk;
}

/* Puts the n spans in order: runs already in order merged pairwise until one remains, through
 * `scratch` (n of them), so the text's spans and the bodies' after them take one pass. */
static void spans_sort(litryn_text_source_span *spans, litryn_text_source_span *scratch, size_t n)
{
    for (size_t runs = 2; runs > 1;)
    {
        runs = 0;
        for (size_t lo = 0; lo < n; ++runs)
        {
            size_t mid = lo + 1;
            while (mid < n && !span_before(&spans[mid], &spans[mid - 1]))
            {
                ++mid;
            }
            size_t hi = mid;
            while (hi < n && (hi == mid || !span_before(&spans[hi], &spans[hi - 1])))
            {
                ++hi;
            }
            size_t i = lo;
            size_t j = mid;
            for (size_t k = lo; k < hi; ++k)
            {
                scratch[k] = j == hi || (i < mid && !span_before(&spans[j], &spans[i]))
                                 ? spans[i++]
                                 : spans[j++];
            }
            memcpy(spans + lo, scratch + lo, (hi - lo) * sizeof(*spans));
            lo = hi;
        }
    }
}

static bool has_marker(const litryn_text_paragraph *p)
{
    return !p->object && !p->marker_origin.source_entry &&
           (p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || p->transient);
}

/* Index marker starts even where a written span has unknown reaches or overlaps another.
 * Empty paragraphs share a logical offset and have no written mappings. */
static litryn_result order_spans(const litryn_text_itemization *r, litryn_text_source_index *x)
{
    const litryn_text_chunk_place *places = r->chunks.data;
    const litryn_text_supplier *suppliers = r->suppliers.data;
    const litryn_text_paragraph *paragraphs = r->paragraphs.data;
    /* A diagnostic can end realization with an unfinished paragraph and no closing
     * chunk. Each range still indexes precisely the records actually available. */
    const size_t records =
        r->chunks.length > r->paragraphs.length ? r->chunks.length : r->paragraphs.length;
    litryn_result status =
        litryn_vector_init(&x->spans, r->chunk_allocator, sizeof(litryn_text_source_span),
                           _Alignof(litryn_text_source_span));
    size_t written = 0;
    x->nested = true;
    for (size_t i = 0; i < records; ++i)
    {
        size_t start;
        size_t end;
        x->marker_count += i < r->paragraphs.length && has_marker(&paragraphs[i]);
        if (i < r->chunks.length && x->nested)
        {
            x->nested = places[i].chunk->reaches != NULL;
            written += x->nested && chunk_span(suppliers, &places[i], &start, &end);
        }
    }
    written = x->nested ? written : 0;
    if (written > SIZE_MAX - x->marker_count)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t count = x->marker_count + written;
    if (status != LITRYN_OK || !count)
    {
        return status;
    }
    status = litryn_vector_reserve_exact(&x->spans, count);
    litryn_text_source_span *scratch = NULL;
    const size_t bytes = (written > x->marker_count ? written : x->marker_count) * sizeof(*scratch);
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(r->allocator, bytes, _Alignof(litryn_text_source_span),
                                 (void **)&scratch);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_text_source_span *markers = x->spans.data;
    litryn_text_source_span *spans = markers + x->marker_count;
    size_t marker = 0;
    for (size_t i = 0, k = 0; i < records; ++i)
    {
        size_t start;
        size_t end;
        if (i < r->paragraphs.length && has_marker(&paragraphs[i]))
        {
            markers[marker++] =
                (litryn_text_source_span){.chunk = i, .start = paragraphs[i].marker_origin.start};
        }
        if (written && i < r->chunks.length && chunk_span(suppliers, &places[i], &start, &end))
        {
            spans[k++] = (litryn_text_source_span){i, start, end, SIZE_MAX};
        }
    }
    x->spans.length = count;
    spans_sort(markers, scratch, x->marker_count);
    spans_sort(spans, scratch, written);
    litryn_deallocate(r->allocator, scratch, bytes, _Alignof(litryn_text_source_span));
    /* The spans open at each one's start are its parent's chain, so the chain is the stack. */
    size_t open = SIZE_MAX;
    for (size_t i = 0; i < written; ++i)
    {
        while (open != SIZE_MAX && spans[open].end <= spans[i].start)
        {
            open = spans[open].parent;
        }
        if (open != SIZE_MAX && spans[i].end > spans[open].end)
        {
            x->nested = false;
            return LITRYN_OK; /* Overlapping: no spans, every mapping is read. */
        }
        spans[i].parent = open;
        open = i;
    }
    return LITRYN_OK;
}

/* Reads the chunk at `place` for byte `at`: the written mapping starting last at or before it (of
 * two alike, the one giving the greater position) if after *start, whether it holds `at` (*held:
 * `at` at its start or end, or inside it where its bytes are as many as its text's), and whether
 * one ends at or after it (*reaches). */
static void chunk_position(const litryn_text_itemization_view *v,
                           const litryn_text_chunk_place *place, size_t at, bool *found,
                           size_t *start, size_t *position, bool *held, bool *reaches,
                           size_t *visited)
{
    for (size_t m = 0; m < place->chunk->mapping_count; ++m)
    {
        const litryn_text_mapping_record r = litryn_text_chunk_mapping(place->chunk, m);
        if (visited)
        {
            ++*visited;
        }
        if (r.source_entry || !r.origin_length)
        {
            continue;
        }
        const size_t from = v->suppliers[place->supplier + r.supplier].origin_base + r.origin_start;
        *reaches = *reaches || from >= at || r.origin_length >= at - from;
        if (from > at)
        {
            continue;
        }
        const size_t into = at - from;
        const size_t here =
            place->logical + r.logical_start + (into < r.logical_length ? into : r.logical_length);
        if (!*found || from > *start || (from == *start && here > *position))
        {
            *found = true;
            *start = from;
            *position = here;
            /* A mapping of text written as it reads holds every byte of it; one written
             * otherwise (an atom's name, an escape) its edges alone. */
            *held = into == 0 || into == r.origin_length ||
                    (into < r.origin_length && r.origin_length == r.logical_length);
        }
    }
}

/* The first span starting past `at`, found by halving. */
static size_t span_past(const litryn_text_source_span *spans, size_t count, size_t at,
                        size_t *visited)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (visited)
        {
            ++*visited;
        }
        if (spans[mid].start <= at)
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

size_t litryn_text_source_marker(const litryn_text_source_index *x, size_t at, size_t *visited)
{
    if (!x || !x->marker_count)
    {
        return SIZE_MAX;
    }
    const litryn_text_source_span *markers = x->spans.data;
    const size_t past = span_past(markers, x->marker_count, at, visited);
    if (!past || markers[past - 1].start != at || (past > 1 && markers[past - 2].start == at))
    {
        return SIZE_MAX;
    }
    return markers[past - 1].chunk;
}

/* The written mapping starting last at or before `at` (*found, *position its place for `at`) and
 * whether one ends at or after it (*reaches), by the spans, `lo` the first starting past `at`, or,
 * without them, from every chunk. */
static void source_place(const litryn_text_itemization_view *v, size_t at, size_t lo,
                         size_t *position, size_t *visited, bool *found, bool *held, bool *reaches)
{
    *found = false;
    *held = false;
    *reaches = false;
    size_t start = 0;
    if (!v->spans)
    {
        for (size_t i = 0; i < v->chunk_count; ++i)
        {
            chunk_position(v, &v->chunks[i], at, found, &start, position, held, reaches, visited);
        }
        return;
    }
    /* The span starting last at or before `at`, then while one ends before it the span holding
     * it: every span between them ends before the one found starts, and every span after it
     * starts after `at`. */
    *reaches = lo < v->span_count;
    for (size_t k = lo ? lo - 1 : SIZE_MAX; k != SIZE_MAX; k = v->spans[k].parent)
    {
        chunk_position(v, &v->chunks[v->spans[k].chunk], at, found, &start, position, held, reaches,
                       visited);
        if (v->spans[k].end >= at)
        {
            break;
        }
    }
}

bool litryn_text_source_position(const litryn_text_itemization_view *v, size_t at, size_t *position,
                                 size_t *visited)
{
    bool found;
    bool held;
    bool reaches;
    source_place(v, at, v->spans ? span_past(v->spans, v->span_count, at, visited) : 0, position,
                 visited, &found, &held, &reaches);
    return found && reaches;
}

bool litryn_text_source_position_read_all(const litryn_text_itemization_view *v, size_t at,
                                          size_t *position)
{
    litryn_text_itemization_view every = *v;
    every.spans = NULL;
    every.span_count = 0;
    return litryn_text_source_position(&every, at, position, NULL);
}

bool litryn_text_source_before(const litryn_text_itemization_view *v, size_t at, size_t *position,
                               bool *held, size_t *visited)
{
    bool found;
    bool reaches;
    source_place(v, at, v->spans ? span_past(v->spans, v->span_count, at, visited) : 0, position,
                 visited, &found, held, &reaches);
    return found;
}

/* Reads the chunk at `place` for the written mapping starting first at or after `at` (of two
 * alike, the one starting earlier in the text). */
static void chunk_after(const litryn_text_itemization_view *v, const litryn_text_chunk_place *place,
                        size_t at, bool *found, size_t *start, size_t *position, size_t *visited)
{
    for (size_t m = 0; m < place->chunk->mapping_count; ++m)
    {
        const litryn_text_mapping_record r = litryn_text_chunk_mapping(place->chunk, m);
        if (visited)
        {
            ++*visited;
        }
        if (r.source_entry || !r.origin_length)
        {
            continue;
        }
        const size_t from = v->suppliers[place->supplier + r.supplier].origin_base + r.origin_start;
        const size_t here = place->logical + r.logical_start;
        if (from >= at && (!*found || from < *start || (from == *start && here < *position)))
        {
            *found = true;
            *start = from;
            *position = here;
        }
    }
}

bool litryn_text_source_around(const litryn_text_itemization_view *v, size_t at, size_t *before,
                               bool *held, size_t *after, bool *later, size_t *visited)
{
    bool found = false;
    bool reaches;
    size_t start = 0;
    *later = false;
    const size_t lo = v->spans ? span_past(v->spans, v->span_count, at, visited) : 0;
    source_place(v, at, lo, before, visited, &found, held, &reaches);
    if (found && *held)
    {
        return true;
    }
    if (!v->spans)
    {
        for (size_t i = 0; i < v->chunk_count; ++i)
        {
            chunk_after(v, &v->chunks[i], at, later, &start, after, visited);
        }
        return found;
    }
    /* After: the spans holding the one starting last at or before `at`, and the first starting
     * past it: a span among neither ended before that one began, so its mappings start before
     * `at`, and a later one starts after the first past it. */
    for (size_t k = lo ? lo - 1 : SIZE_MAX; k != SIZE_MAX; k = v->spans[k].parent)
    {
        chunk_after(v, &v->chunks[v->spans[k].chunk], at, later, &start, after, visited);
    }
    if (lo < v->span_count)
    {
        chunk_after(v, &v->chunks[v->spans[lo].chunk], at, later, &start, after, visited);
    }
    return found;
}

void litryn_text_places_release(litryn_vector *places)
{
    litryn_text_chunk_place *p = places->data;
    for (size_t i = 0; i < places->length; ++i)
    {
        litryn_text_chunk_drop(p[i].chunk);
    }
    litryn_vector_destroy(places);
}

const litryn_text_source_index *
litryn_text_itemization_source_index(const litryn_text_itemization *r)
{
    return r ? r->index : NULL;
}

void litryn_text_source_index_hold(const litryn_text_source_index *x)
{
    ++((litryn_text_source_index *)(void *)(uintptr_t)x)->references;
}

void litryn_text_source_index_drop(const litryn_text_source_index *held)
{
    litryn_text_source_index *x = (litryn_text_source_index *)(void *)(uintptr_t)held;
    if (!x || --x->references)
    {
        return;
    }
    litryn_text_places_release(&x->places);
    litryn_vector_destroy(&x->suppliers);
    litryn_vector_destroy(&x->spans);
    litryn_deallocate(x->allocator, x, sizeof(*x), _Alignof(litryn_text_source_index));
}

bool litryn_text_source_index_made_with(const litryn_text_source_index *x, litryn_allocator a)
{
    return x && x->allocator.user == a.user && x->allocator.allocate == a.allocate &&
           x->allocator.deallocate == a.deallocate;
}

static void written_spans(const litryn_text_source_index *x, litryn_text_itemization_view *v)
{
    if (x->nested && x->spans.data)
    {
        const litryn_text_source_span *spans = x->spans.data;
        v->spans = spans + x->marker_count;
        v->span_count = x->spans.length - x->marker_count;
    }
}

litryn_text_itemization_view litryn_text_source_index_view(const litryn_text_source_index *x)
{
    litryn_text_itemization_view view = {.chunks = x->places.data,
                                         .chunk_count = x->places.length,
                                         .suppliers = x->suppliers.data,
                                         .supplier_count = x->suppliers.length};
    written_spans(x, &view);
    return view;
}

litryn_result litryn_text_itemization_get(const litryn_text_itemization *result,
                                          litryn_text_itemization_view *out)
{
    if (result == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_text_itemization_view){.typography = result->typography,
                                          .has_source = result->has_source,
                                          .source = result->source,
                                          .utf8 = result->bytes.data,
                                          .utf8_length = result->bytes.length,
                                          .paragraphs = result->paragraphs.data,
                                          .paragraph_count = result->paragraphs.length,
                                          .item_count = result->item_count,
                                          .mapping_count = result->mapping_count,
                                          .boundaries = result->boundaries.data,
                                          .boundary_count = result->boundaries.length,
                                          .chunks = result->chunks.data,
                                          .chunk_count = result->chunks.length,
                                          .suppliers = result->suppliers.data,
                                          .supplier_count = result->suppliers.length,
                                          .objects = result->objects.data,
                                          .object_count = result->objects.length,
                                          .math_bytes = result->math_bytes.data,
                                          .math_bytes_length = result->math_bytes.length,
                                          .chunk_allocator = result->chunk_allocator};
    if (result->index)
    {
        written_spans(result->index, out);
    }
    return LITRYN_OK;
}

litryn_result litryn_text_itemization_lasting(litryn_text_itemization *r, litryn_allocator chunks)
{
    if (r->chunks.data || r->suppliers.data || r->index || !litryn_allocator_is_valid(chunks))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r->chunk_allocator = chunks;
    r->chunks.allocator = r->suppliers.allocator = chunks;
    return LITRYN_OK;
}

litryn_result litryn_text_itemization_seal(litryn_text_itemization *r)
{
    if (r->index)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_source_index *x = NULL;
    litryn_result made = litryn_allocate(r->chunk_allocator, sizeof(*x),
                                         _Alignof(litryn_text_source_index), (void **)&x);
    if (made != LITRYN_OK)
    {
        return made;
    }
    *x = (litryn_text_source_index){.allocator = r->chunk_allocator,
                                    .references = 1,
                                    .places = r->chunks,
                                    .suppliers = r->suppliers};
    made = order_spans(r, x);
    if (made != LITRYN_OK)
    {
        litryn_vector_destroy(&x->spans);
        litryn_deallocate(x->allocator, x, sizeof(*x), _Alignof(litryn_text_source_index));
        return made;
    }
    /* The open paragraph is now in the chunks. A view holding the sealed
     * text does not need the builder's high-water item and mapping buffers. */
    litryn_vector_destroy(&r->items);
    litryn_vector_destroy(&r->mappings);
    r->index = x;
    return LITRYN_OK;
}

size_t litryn_text_itemization_lasting_bytes(const litryn_text_itemization *r)
{
    return r->chunk_bytes + r->chunks.capacity * r->chunks.element_size +
           r->suppliers.capacity * r->suppliers.element_size +
           (r->index ? sizeof(litryn_text_source_index) +
                           r->index->spans.capacity * r->index->spans.element_size
                     : 0);
}
