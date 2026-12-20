#include "hash_slot.h"
#include "litryn/vector.h"
#include "math_parse.h"
#include "source_cursor.h"
#include "space_kind.h"
#include "text_flow.h"
#include "utf8.h"
#include <string.h>

typedef struct frame
{
    size_t context, expected_children, children;
    bool paragraph;
} frame;

typedef litryn_text_flow_builder builder;

#define TRY(expression) \
    do \
    { \
        litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK || b->report.outcome != LITRYN_TEXT_ITEMIZED) \
        { \
            return status_; \
        } \
    } while (0)

/* Status only: the chunk helpers run outside any builder. */
#define PASS(expression) \
    do \
    { \
        const litryn_result pass_ = (expression); \
        if (pass_ != LITRYN_OK) \
        { \
            return pass_; \
        } \
    } while (0)

static bool same_owner(litryn_flow_owner a, litryn_flow_owner b)
{
    return a.domain == b.domain && a.occurrence == b.occurrence && a.construction == b.construction;
}

static void chunk_release(litryn_text_chunk *c)
{
    if (c && !--c->references)
    {
        litryn_deallocate(c->allocator, c, c->bytes_held, _Alignof(litryn_text_chunk));
    }
}

/* What a chunk is made from beyond the scratch records: when it can be made again or kept, the
 * fragments its paragraph was built from, those of empty paragraphs before it first, each such
 * paragraph ended after the fragment count `ends` names (litryn_text_fragment_record.ends), its
 * generated texts' bytes, and what building it charged. */
typedef struct chunk_source
{
    const litryn_typography_fragment *fragments;
    size_t fragment_count;
    const size_t *ends;
    size_t end_count;
    const unsigned char *generated;
    size_t generated_length;
    bool keepable, replayable;
    litryn_text_locate_fn locate;
    void *locate_user;
    litryn_text_chunk_charges charges;
} chunk_source;

/* The supplier a mapping or fragment names, among those from `first`: appended when new unless
 * `find` (then SIZE_MAX when absent). */
static litryn_result supplier_of(litryn_text_itemization *r, size_t first, litryn_flow_owner owner,
                                 litryn_authored_handle text, size_t context, size_t origin,
                                 bool find, size_t *out)
{
    const litryn_text_supplier *ss = r->suppliers.data;
    for (size_t k = first; k < r->suppliers.length; ++k)
    {
        if (same_owner(ss[k].owner, owner) && litryn_authored_handle_equal(ss[k].text, text) &&
            ss[k].context == context)
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    if (find)
    {
        *out = SIZE_MAX;
        return LITRYN_OK;
    }
    const litryn_text_supplier made = {
        .owner = owner, .text = text, .context = context, .origin_base = origin};
    *out = r->suppliers.length;
    return litryn_vector_append(&r->suppliers, &made, 1);
}

static litryn_result chunk_room(size_t *total, size_t count, size_t width)
{
    if (count > SIZE_MAX / width || count * width > SIZE_MAX - *total)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *total += count * width;
    return LITRYN_OK;
}

static bool within(size_t start, size_t length, size_t total)
{
    return start <= total && length <= total - start;
}

/* Each supplier's reach (litryn_text_chunk_reach) into `out`, and whether the chunk has them:
 * false for a record outside the chunk or a mapping into an included file. */
static bool chunk_reaches(litryn_text_chunk *c, litryn_text_chunk_reach *out)
{
    for (size_t k = 0; k < c->supplier_count; ++k)
    {
        out[k] =
            (litryn_text_chunk_reach){INT64_MAX, INT64_MAX, INT64_MIN, false, false, INT64_MIN};
    }
    for (size_t i = 0; i < c->mapping_count; ++i)
    {
        const litryn_text_mapping_record record = litryn_text_chunk_mapping(c, i);
        const litryn_text_mapping_record *m = &record;
        if (m->supplier >= c->supplier_count ||
            !within(m->logical_start, m->logical_length, c->byte_count) || m->source_entry ||
            m->origin_length > (size_t)INT64_MAX / 2)
        {
            return false;
        }
        /* An origin before its supplier's base wraps: as a signed offset it is negative. */
        const size_t half = SIZE_MAX / 2;
        if ((m->origin_start <= half && m->origin_start > (size_t)INT64_MAX / 2) ||
            (m->origin_start > half && SIZE_MAX - m->origin_start > (size_t)INT64_MAX / 2))
        {
            return false;
        }
        const int64_t start = m->origin_start <= half ? (int64_t)m->origin_start
                                                      : -(int64_t)(SIZE_MAX - m->origin_start) - 1;
        litryn_text_chunk_reach *r = &out[m->supplier];
        int64_t *least = m->origin_length ? &r->start : &r->empty_start;
        *least = start < *least ? start : *least;
        const int64_t end = start + (int64_t)m->origin_length;
        r->end = end > r->end ? end : r->end;
        if (m->origin_length)
        {
            r->written_end = end > r->written_end ? end : r->written_end;
        }
        r->mapped = true;
    }
    for (size_t i = 0; i < c->item_count; ++i)
    {
        const litryn_text_item_record record = litryn_text_chunk_item(c, i);
        const litryn_text_item_record *item = &record;
        if (!within(item->logical_start, item->logical_length, c->byte_count) ||
            !within(item->first_mapping, item->mapping_count, c->mapping_count))
        {
            return false;
        }
        if (item->mapping_count)
        {
            out[litryn_text_chunk_supplier(c, item->first_mapping)].itemed = true;
        }
        else
        {
            c->unmapped_item = true;
        }
    }
    return true;
}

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

/* The itemization's spans in order, each with its parent; none where a chunk's reaches are not
 * known or two spans overlap without one holding the other. */
static litryn_result order_spans(litryn_text_itemization *r)
{
    const litryn_text_chunk_place *places = r->chunks.data;
    const litryn_text_supplier *suppliers = r->suppliers.data;
    litryn_result status =
        litryn_vector_init(&r->spans, r->chunk_allocator, sizeof(litryn_text_source_span),
                           _Alignof(litryn_text_source_span));
    size_t written = 0;
    for (size_t i = 0; i < r->chunks.length; ++i)
    {
        size_t start;
        size_t end;
        if (!places[i].chunk->reaches)
        {
            return status;
        }
        written += chunk_span(suppliers, &places[i], &start, &end);
    }
    status = status == LITRYN_OK ? litryn_vector_reserve_exact(&r->spans, written) : status;
    litryn_text_source_span *scratch = NULL;
    if (status == LITRYN_OK && written)
    {
        status = litryn_allocate(r->allocator, written * sizeof(*scratch),
                                 _Alignof(litryn_text_source_span), (void **)&scratch);
    }
    if (status != LITRYN_OK)
    {
        litryn_vector_destroy(&r->spans);
        return status;
    }
    litryn_text_source_span *spans = r->spans.data;
    for (size_t i = 0, k = 0; i < r->chunks.length; ++i)
    {
        size_t start;
        size_t end;
        if (chunk_span(suppliers, &places[i], &start, &end))
        {
            spans[k++] = (litryn_text_source_span){i, start, end, SIZE_MAX};
        }
    }
    spans_sort(spans, scratch, written);
    if (scratch)
    {
        litryn_deallocate(r->allocator, scratch, written * sizeof(*scratch),
                          _Alignof(litryn_text_source_span));
    }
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
            return LITRYN_OK; /* Overlapping: no spans, every mapping is read. */
        }
        spans[i].parent = open;
        open = i;
    }
    r->spans.length = written;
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
static size_t span_past(const litryn_text_itemization_view *v, size_t at, size_t *visited)
{
    size_t lo = 0;
    size_t hi = v->span_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (visited)
        {
            ++*visited;
        }
        if (v->spans[mid].start <= at)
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
    source_place(v, at, v->spans ? span_past(v, at, visited) : 0, position, visited, &found, &held,
                 &reaches);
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
    source_place(v, at, v->spans ? span_past(v, at, visited) : 0, position, visited, &found, held,
                 &reaches);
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
    const size_t lo = v->spans ? span_past(v, at, visited) : 0;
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

/* Scratch mapping m as its chunk's record, its supplier already made. */
static litryn_result mapping_record(litryn_text_itemization *r, size_t first_supplier,
                                    size_t bytes_from, const litryn_text_mapping *m,
                                    litryn_text_mapping_record *out)
{
    size_t k;
    PASS(supplier_of(r, first_supplier, m->owner, m->text, m->context, 0, true, &k));
    if (k == SIZE_MAX || m->logical_start < bytes_from)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_supplier *ss = r->suppliers.data;
    *out = (litryn_text_mapping_record){.supplier = k - first_supplier,
                                        .generated_start = m->generated_start,
                                        .generated_length = m->generated_length,
                                        .fragment_index = m->fragment_index,
                                        .source_entry = m->origin.source_entry,
                                        .origin_occurrence = m->origin.occurrence,
                                        .origin_role = m->origin.role,
                                        .origin_start = m->origin.start - ss[k].origin_base,
                                        .origin_length = m->origin.length,
                                        .logical_start = m->logical_start - bytes_from,
                                        .logical_length = m->logical_length,
                                        .role = m->role};
    return LITRYN_OK;
}

/* Scratch item t as its chunk's record, its mappings from `base` on. */
static litryn_result item_record(const litryn_text_itemization *r, size_t bytes_from, size_t base,
                                 const litryn_text_item *t, litryn_text_item_record *out)
{
    const size_t mappings = r->mappings.length;
    const litryn_text_mapping *ms = r->mappings.data;
    if (t->logical_start < bytes_from || t->first_mapping < base ||
        t->first_mapping + t->mapping_count > base + mappings ||
        (t->mapping_count && ms[t->first_mapping - base].context != t->context))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_text_item_record){.kind = t->kind,
                                     .suppression = t->suppression,
                                     .logical_start = t->logical_start - bytes_from,
                                     .logical_length = t->logical_length,
                                     .first_mapping = t->first_mapping - base,
                                     .mapping_count = t->mapping_count};
    return LITRYN_OK;
}

/* The scratch records and the bytes since the open chunk began as one chunk, its suppliers
 * appended to r->suppliers. */
static litryn_result chunk_make(litryn_text_itemization *r, const chunk_source *source,
                                litryn_text_chunk_place *out)
{
    const size_t items = r->items.length;
    const size_t mappings = r->mappings.length;
    const size_t bytes_from = r->chunk_logical;
    const size_t text = r->bytes.length - bytes_from;
    const size_t first_supplier = r->suppliers.length;
    const litryn_text_mapping *ms = r->mappings.data;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < mappings; ++i)
    {
        size_t k;
        status = supplier_of(r, first_supplier, ms[i].owner, ms[i].text, ms[i].context,
                             ms[i].origin.start, false, &k);
    }
    const size_t suppliers = r->suppliers.length - first_supplier;
    /* Its records packed, unless a number does not fit. */
    const litryn_text_item *is = r->items.data;
    const size_t base = r->mapping_count; /* Mappings already in chunks. */
    bool wide = false;
    for (size_t i = 0; status == LITRYN_OK && !wide && i < mappings; ++i)
    {
        litryn_text_mapping_record m;
        status = mapping_record(r, first_supplier, bytes_from, &ms[i], &m);
        litryn_text_mapping_packed packed;
        wide = status == LITRYN_OK && !litryn_text_mapping_pack(&m, &packed);
    }
    for (size_t i = 0; status == LITRYN_OK && !wide && i < items; ++i)
    {
        litryn_text_item_record t;
        status = item_record(r, bytes_from, base, &is[i], &t);
        litryn_text_item_packed packed;
        wide = status == LITRYN_OK && !litryn_text_item_pack(&t, &packed);
    }
    /* Its fragments only when every fragment names a supplier with a record, and its locators when
     * also every Text has a locator and the domain gives them. */
    bool recorded =
        status == LITRYN_OK && (source->keepable || source->replayable) && source->fragment_count;
    bool keepable = recorded && source->keepable && source->locate;
    const size_t fragments = recorded ? source->fragment_count : 0;
    const size_t generated = recorded ? source->generated_length : 0;
    const size_t item_width =
        wide ? sizeof(litryn_text_item_record) : sizeof(litryn_text_item_packed);
    const size_t mapping_width =
        wide ? sizeof(litryn_text_mapping_record) : sizeof(litryn_text_mapping_packed);
    size_t total = sizeof(litryn_text_chunk);
    if (status == LITRYN_OK)
    {
        status = chunk_room(&total, fragments, sizeof(litryn_text_fragment_record));
    }
    if (status == LITRYN_OK)
    {
        status = chunk_room(&total, keepable ? suppliers : 0, sizeof(litryn_u64));
    }
    if (status == LITRYN_OK)
    {
        status = chunk_room(&total, suppliers, sizeof(litryn_text_chunk_reach));
    }
    if (status == LITRYN_OK)
    {
        status = chunk_room(&total, items, item_width);
    }
    if (status == LITRYN_OK)
    {
        status = chunk_room(&total, mappings, mapping_width);
    }
    if (status == LITRYN_OK)
    {
        status = chunk_room(&total, text, 1);
    }
    if (status == LITRYN_OK)
    {
        status = chunk_room(&total, generated, 1);
    }
    unsigned char *memory = NULL;
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(r->chunk_allocator, total, _Alignof(litryn_text_chunk),
                                 (void **)&memory);
    }
    if (status != LITRYN_OK)
    {
        r->suppliers.length = first_supplier;
        return status;
    }
    /* Widest alignment first: fragments, locators and reaches, then the records (packed ones
     * 4-byte aligned), then the bytes. */
    litryn_text_chunk *c = (litryn_text_chunk *)(void *)memory;
    size_t at = sizeof(*c);
    litryn_text_fragment_record *fr = (litryn_text_fragment_record *)(void *)(memory + at);
    at += fragments * sizeof(*fr);
    litryn_u64 *lr = (litryn_u64 *)(void *)(memory + at);
    at += (keepable ? suppliers : 0) * sizeof(*lr);
    litryn_text_chunk_reach *rr = (litryn_text_chunk_reach *)(void *)(memory + at);
    at += suppliers * sizeof(*rr);
    void *ir = memory + at;
    at += items * item_width;
    void *mr = memory + at;
    at += mappings * mapping_width;
    unsigned char *br = memory + at;
    unsigned char *gr = br + text;
    *c = (litryn_text_chunk){.allocator = r->chunk_allocator,
                             .references = 1,
                             .bytes_held = total,
                             .item_count = items,
                             .mapping_count = mappings,
                             .byte_count = text,
                             .supplier_count = suppliers,
                             .fragment_count = fragments,
                             .packed_items = wide ? NULL : (litryn_text_item_packed *)ir,
                             .packed_mappings = wide ? NULL : (litryn_text_mapping_packed *)mr,
                             .wide_items = wide ? (litryn_text_item_record *)ir : NULL,
                             .wide_mappings = wide ? (litryn_text_mapping_record *)mr : NULL,
                             .bytes = br,
                             .fragments = fr,
                             .generated = gr,
                             .generated_length = generated,
                             .locators = keepable ? lr : NULL,
                             .charges = source->charges};
    const litryn_text_supplier *ss = r->suppliers.data;
    for (size_t i = 0; status == LITRYN_OK && i < mappings; ++i)
    {
        litryn_text_mapping_record m;
        status = mapping_record(r, first_supplier, bytes_from, &ms[i], &m);
        if (status == LITRYN_OK && wide)
        {
            ((litryn_text_mapping_record *)mr)[i] = m;
        }
        else if (status == LITRYN_OK)
        {
            (void)litryn_text_mapping_pack(&m, &((litryn_text_mapping_packed *)mr)[i]);
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < items; ++i)
    {
        litryn_text_item_record t;
        status = item_record(r, bytes_from, base, &is[i], &t);
        if (status == LITRYN_OK && wide)
        {
            ((litryn_text_item_record *)ir)[i] = t;
        }
        else if (status == LITRYN_OK)
        {
            (void)litryn_text_item_pack(&t, &((litryn_text_item_packed *)ir)[i]);
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < fragments; ++i)
    {
        const litryn_typography_fragment *f = &source->fragments[i];
        size_t k;
        status = supplier_of(r, first_supplier, f->owner, f->text, f->context, 0, true, &k);
        if (status == LITRYN_OK && k == SIZE_MAX)
        {
            recorded = keepable = false; /* It made no record: made again and kept by none. */
            break;
        }
        /* A generated text's origin is its bytes' place among the chunk's generated bytes. */
        const bool made = f->owner.domain == LITRYN_FLOW_GENERATED;
        fr[i] = (litryn_text_fragment_record){.supplier = k - first_supplier,
                                              .fragment_index = f->fragment_index,
                                              .kind = f->authored.kind,
                                              .value = f->authored.value,
                                              .domain = f->owner.domain,
                                              .origin_start = f->authored.origin.start -
                                                              (made ? 0 : ss[k].origin_base),
                                              .origin_length = f->authored.origin.length};
    }
    for (size_t e = 0; status == LITRYN_OK && recorded && e < source->end_count; ++e)
    {
        fr[source->ends[e] - 1].ends = true;
    }
    for (size_t k = 0; status == LITRYN_OK && keepable && k < suppliers; ++k)
    {
        litryn_u64 token = 0;
        if (litryn_authored_handle_is_valid(ss[first_supplier + k].text) &&
            (!source->locate(source->locate_user, ss[first_supplier + k].text, &token) || !token))
        {
            keepable = false;
        }
        lr[k] = token;
    }
    if (status != LITRYN_OK)
    {
        r->suppliers.length = first_supplier;
        chunk_release(c);
        return status;
    }
    c->keepable = keepable;
    c->replayable = recorded;
    if (!recorded)
    {
        c->fragment_count = c->generated_length = 0;
    }
    if (!keepable)
    {
        c->locators = NULL;
    }
    c->reaches = chunk_reaches(c, rr) ? rr : NULL;
    if (text)
    {
        memcpy(br, (const unsigned char *)r->bytes.data + bytes_from, text);
    }
    if (c->generated_length)
    {
        memcpy(gr, source->generated, c->generated_length);
    }
    *out = (litryn_text_chunk_place){.chunk = c, .logical = bytes_from, .supplier = first_supplier};
    return LITRYN_OK;
}

/* The records since the last chunk, and the bytes since it, as the next chunk: chunk i ends
 * where paragraph i ends (closed when the paragraph is), the last holds what follows the last.
 * The scratch vectors then hold only what follows. */
static litryn_result chunk_records(litryn_text_itemization *r, const chunk_source *source)
{
    litryn_text_chunk_place place;
    PASS(chunk_make(r, source, &place));
    place.item = r->item_count;
    place.mapping = r->mapping_count;
    const litryn_result appended = litryn_vector_append(&r->chunks, &place, 1);
    if (appended != LITRYN_OK)
    {
        chunk_release((litryn_text_chunk *)(void *)place.chunk);
        return appended;
    }
    r->chunk_bytes += place.chunk->bytes_held;
    r->item_count += r->items.length;
    r->mapping_count += r->mappings.length;
    r->chunk_logical = r->bytes.length;
    litryn_vector_clear(&r->items);
    litryn_vector_clear(&r->mappings);
    return LITRYN_OK;
}

static litryn_result chunk_trailing(litryn_text_itemization *r)
{
    if (r->chunks.length != r->paragraphs.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const chunk_source none = {0};
    PASS(chunk_records(r, &none));
    litryn_vector_destroy(&r->items);
    litryn_vector_destroy(&r->mappings);
    return LITRYN_OK;
}

struct litryn_text_chunk_set
{
    litryn_allocator allocator;
    size_t slots; /* A power of two, more than twice the chunks. */
    litryn_u64 *tokens;
    litryn_text_chunk **chunks; /* NULL in a slot whose token two chunks share. */
};

/* The token a chunk is found by: its first fragment's Text locator with one. */
static litryn_u64 chunk_key(const litryn_text_chunk *c)
{
    for (size_t i = 0; i < c->fragment_count; ++i)
    {
        const litryn_u64 token = c->locators[c->fragments[i].supplier];
        if (token)
        {
            return token;
        }
    }
    return 0;
}

static size_t slot_of(const litryn_text_chunk_set *set, litryn_u64 token)
{
    size_t k = litryn_hash_slot(token, set->slots - 1);
    while (set->tokens[k] && set->tokens[k] != token)
    {
        k = (k + 1) & (set->slots - 1);
    }
    return k;
}

litryn_result litryn_text_chunk_set_create(litryn_allocator allocator,
                                           const litryn_text_itemization *items,
                                           litryn_text_chunk_set **out)
{
    if (!litryn_allocator_is_valid(allocator) || !items || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_chunk_place *places = items->chunks.data;
    size_t slots = 2;
    while (slots < 2 * items->chunks.length + 2)
    {
        if (slots > SIZE_MAX / 2 / sizeof(litryn_text_chunk *))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        slots *= 2;
    }
    litryn_text_chunk_set *set = NULL;
    PASS(litryn_allocate(allocator, sizeof(*set), _Alignof(litryn_text_chunk_set), (void **)&set));
    *set = (litryn_text_chunk_set){.allocator = allocator, .slots = slots};
    litryn_result status = litryn_allocate(allocator, slots * sizeof(litryn_u64),
                                           _Alignof(litryn_u64), (void **)&set->tokens);
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(allocator, slots * sizeof(litryn_text_chunk *),
                                 _Alignof(litryn_text_chunk *), (void **)&set->chunks);
    }
    if (status != LITRYN_OK)
    {
        if (set->tokens)
        {
            litryn_deallocate(allocator, set->tokens, slots * sizeof(litryn_u64),
                              _Alignof(litryn_u64));
        }
        litryn_deallocate(allocator, set, sizeof(*set), _Alignof(litryn_text_chunk_set));
        return status;
    }
    memset(set->tokens, 0, slots * sizeof(litryn_u64));
    memset((void *)set->chunks, 0, slots * sizeof(litryn_text_chunk *));
    for (size_t i = 0; i < items->chunks.length; ++i)
    {
        litryn_text_chunk *c = (litryn_text_chunk *)(void *)places[i].chunk;
        const litryn_u64 token = c->keepable ? chunk_key(c) : 0;
        if (!token)
        {
            continue;
        }
        const size_t k = slot_of(set, token);
        if (set->tokens[k])
        {
            chunk_release(set->chunks[k]); /* Shared: neither is found. */
            set->chunks[k] = NULL;
            continue;
        }
        set->tokens[k] = token;
        set->chunks[k] = c;
        ++c->references;
    }
    *out = set;
    return LITRYN_OK;
}

void litryn_text_chunk_set_destroy(litryn_text_chunk_set *set)
{
    if (!set)
    {
        return;
    }
    for (size_t k = 0; k < set->slots; ++k)
    {
        chunk_release(set->chunks[k]);
    }
    litryn_deallocate(set->allocator, (void *)set->chunks, set->slots * sizeof(litryn_text_chunk *),
                      _Alignof(litryn_text_chunk *));
    litryn_deallocate(set->allocator, set->tokens, set->slots * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    litryn_deallocate(set->allocator, set, sizeof(*set), _Alignof(litryn_text_chunk_set));
}

#undef PASS

/* The paragraph just finished, with what came before it since the last, as its chunk. */
static litryn_result chunk_close(builder *b)
{
    litryn_text_itemization *r = b->result;
    if (b->pending != r->items.length || r->chunks.length + 1 != r->paragraphs.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_paragraph *p =
        &((const litryn_text_paragraph *)r->paragraphs.data)[r->paragraphs.length - 1];
    chunk_source source = {.fragments = b->log.data,
                           .fragment_count = b->log.length,
                           .ends = b->ends.data,
                           .end_count = b->ends.length,
                           .generated = b->generated.data,
                           .generated_length = b->generated.length,
                           .locate = b->locate,
                           .locate_user = b->locate_user,
                           .keepable = b->keepable && p->kind == LITRYN_TEXT_PARAGRAPH_TEXT &&
                                       !p->heading_level && !p->list_marker,
                           .replayable = b->replayable && p->kind == LITRYN_TEXT_PARAGRAPH_TEXT &&
                                         !p->list_marker};
    if (source.keepable && b->budget)
    {
        source.charges =
            (litryn_text_chunk_charges){.visits = b->budget->visits - b->charged.visits,
                                        .bytes = b->budget->bytes - b->charged.bytes,
                                        .records = b->budget->records - b->charged.records,
                                        .logical = b->budget->logical - b->charged.logical};
    }
    source.charges.fragments = b->report.work.fragments - b->worked.fragments;
    source.charges.source_spans = b->report.work.source_spans - b->worked.source_spans;
    source.charges.source_bytes = b->report.work.source_bytes - b->worked.source_bytes;
    const litryn_result status = chunk_records(r, &source);
    litryn_vector_clear(&b->log);
    litryn_vector_clear(&b->ends);
    litryn_vector_clear(&b->generated);
    b->keepable = b->replayable = b->lead = false;
    b->pending = 0;
    b->group = SIZE_MAX;
    return status;
}

static litryn_result fragment_materialize(builder *b, const litryn_typography_fragment *fragment);

/* The logged fragments built in order, as they would have been as they came. */
static litryn_result replay(builder *b)
{
    b->deferring = false;
    const litryn_typography_fragment *fs = b->log.data;
    for (size_t i = 0; i < b->log.length; ++i)
    {
        TRY(fragment_materialize(b, &fs[i]));
    }
    return LITRYN_OK;
}

static bool same_key(const litryn_text_supplier *a, const litryn_typography_fragment *f)
{
    return same_owner(a->owner, f->owner) && litryn_authored_handle_equal(a->text, f->text) &&
           a->context == f->context;
}

/* The open paragraph as the previous itemization's chunk its logged fragments match, if one does:
 * the same fragments of the same Texts (by locator), each supplier's origins laid out as there,
 * its suppliers this evaluation's. Its records are then that chunk's, its charges replayed. A
 * locator names one node for its domain's life and pages are immutable, so a Text whose bytes
 * changed is a new node with a new locator: equal locators and origin lengths are equal bytes.
 * Records read no context's values (verbatim text, which reads its literal mode, is never kept),
 * only which fragments share a supplier, checked here. */
static litryn_result keep(builder *b, bool *kept)
{
    *kept = false;
    litryn_text_itemization *r = b->result;
    const litryn_typography_fragment *fs = b->log.data;
    const size_t n = b->log.length;
    litryn_u64 key = 0;
    for (size_t i = 0; i < n && !key; ++i)
    {
        if (litryn_authored_handle_is_valid(fs[i].text) &&
            !b->locate(b->locate_user, fs[i].text, &key))
        {
            return LITRYN_OK;
        }
    }
    const litryn_text_chunk_set *set = b->previous;
    const size_t k = key ? slot_of(set, key) : 0;
    litryn_text_chunk *c = key && set->tokens[k] == key ? set->chunks[k] : NULL;
    if (!c || c->fragment_count != n || r->items.length || r->mappings.length ||
        r->bytes.length != r->chunk_logical || r->chunks.length + 1 != r->paragraphs.length)
    {
        return LITRYN_OK;
    }
    const size_t first = r->suppliers.length;
    TRY(litryn_vector_reserve(&r->suppliers, first + c->supplier_count));
    litryn_text_supplier *made = (litryn_text_supplier *)r->suppliers.data + first;
    for (size_t j = 0; j < c->supplier_count; ++j)
    {
        made[j] =
            (litryn_text_supplier){.owner = {.domain = LITRYN_FLOW_MIXED}, .context = SIZE_MAX};
    }
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_text_fragment_record *x = &c->fragments[i];
        const litryn_typography_fragment *f = &fs[i];
        if (x->ends || x->supplier >= c->supplier_count || x->kind != f->authored.kind ||
            x->value != f->authored.value || x->fragment_index != f->fragment_index ||
            x->domain != f->owner.domain || x->origin_length != f->authored.origin.length)
        {
            return LITRYN_OK;
        }
        litryn_text_supplier *t = &made[x->supplier];
        const size_t base = f->authored.origin.start - x->origin_start;
        if (t->context == SIZE_MAX)
        {
            litryn_u64 token = 0;
            if (litryn_authored_handle_is_valid(f->text) &&
                !b->locate(b->locate_user, f->text, &token))
            {
                return LITRYN_OK;
            }
            if (token != c->locators[x->supplier])
            {
                return LITRYN_OK;
            }
            *t = (litryn_text_supplier){
                .owner = f->owner, .text = f->text, .context = f->context, .origin_base = base};
        }
        else if (!same_key(t, f) || t->origin_base != base)
        {
            return LITRYN_OK;
        }
        /* Building merges a fragment into the last mapping by occurrence, context, index and
         * contiguity alone (literal_chunk); fragments of two suppliers that could merge now
         * might not have before. */
        const litryn_typography_fragment *e = i ? &fs[i - 1] : NULL;
        if (e && c->fragments[i - 1].supplier != x->supplier &&
            e->owner.occurrence == f->owner.occurrence && e->context == f->context &&
            e->fragment_index == f->fragment_index &&
            e->authored.origin.start + e->authored.origin.length == f->authored.origin.start)
        {
            return LITRYN_OK;
        }
    }
    /* Every supplier named, and named apart: as building would have found them. */
    for (size_t j = 0; j < c->supplier_count; ++j)
    {
        if (made[j].context == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        for (size_t h = 0; h < j; ++h)
        {
            if (same_owner(made[h].owner, made[j].owner) &&
                litryn_authored_handle_equal(made[h].text, made[j].text) &&
                made[h].context == made[j].context)
            {
                return LITRYN_OK;
            }
        }
    }
    const litryn_text_chunk_charges *q = &c->charges;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, q->visits));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, q->bytes));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, q->records));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_LOGICAL, q->logical));
    b->report.work.fragments += q->fragments;
    b->report.work.source_spans += q->source_spans;
    b->report.work.source_bytes += q->source_bytes;
    const litryn_text_chunk_place place = {.chunk = c,
                                           .logical = r->bytes.length,
                                           .item = r->item_count,
                                           .mapping = r->mapping_count,
                                           .supplier = first};
    TRY(litryn_vector_reserve(&r->bytes, r->bytes.length + c->byte_count));
    TRY(litryn_vector_append(&r->chunks, &place, 1));
    r->suppliers.length = first + c->supplier_count;
    ++c->references;
    r->chunk_bytes += c->bytes_held;
    if (c->byte_count)
    {
        memcpy((unsigned char *)r->bytes.data + r->bytes.length, c->bytes, c->byte_count);
        r->bytes.length += c->byte_count;
    }
    litryn_text_paragraph *p =
        &((litryn_text_paragraph *)r->paragraphs.data)[r->paragraphs.length - 1];
    p->logical_length = c->byte_count;
    p->item_count = c->item_count;
    p->mapping_count = c->mapping_count;
    r->item_count += c->item_count;
    r->mapping_count += c->mapping_count;
    r->chunk_logical = r->bytes.length;
    ++b->report.work.kept_chunks;
    *kept = true;
    return LITRYN_OK;
}

static litryn_result refuse(builder *b, litryn_text_itemize_outcome outcome)
{
    b->report.outcome = outcome;
    return LITRYN_OK;
}

/* The first run in [from, past) of `own`'s bytes that no well-formed UTF-8 holds, in
 * [*run_from, *run_to): the malformed sequences it is made of abut, so the run is maximal, as the
 * source projection's atom is. Both are `past` when there is none. Each byte is read once up to
 * the run's end and the scalar after it. */
static litryn_result malformed_run(const litryn_source *own, size_t from, size_t past,
                                   size_t *run_from, size_t *run_to)
{
    *run_from = *run_to = past;
    if (from >= past)
    {
        return LITRYN_OK;
    }
    litryn_source_cursor cursor;
    const litryn_result sought = litryn_source_cursor_seek(own, from, &cursor);
    if (sought != LITRYN_OK)
    {
        return sought;
    }
    litryn_utf8_decoder decoder = {.valid = true};
    size_t at = from, sequence = from, start = past, end = past;
    while (at < past)
    {
        const unsigned char *bytes;
        size_t count;
        if (!litryn_source_cursor_span(&cursor, &bytes, &count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        count = count > past - at ? past - at : count;
        for (size_t i = 0; i < count;)
        {
            const bool fresh = decoder.have == 0;
            sequence = fresh ? at + i : sequence;
            const bool scalar = litryn_utf8_decode_byte(&decoder, bytes[i]);
            if (decoder.valid)
            {
                if (scalar && start != past)
                {
                    *run_from = start;
                    *run_to = end;
                    return LITRYN_OK;
                }
                ++i;
                continue;
            }
            /* A byte that cannot continue the sequence begins none of it: the sequence ends
             * before it, and the byte is read again as a sequence's first. */
            const bool taken = fresh || (bytes[i] & 0xc0u) == 0x80u;
            start = start == past ? sequence : start;
            end = at + i + taken;
            decoder = (litryn_utf8_decoder){.valid = true};
            i += taken;
        }
        litryn_source_cursor_advance(&cursor, count);
        at += count;
    }
    if (decoder.have != 0)
    {
        start = start == past ? sequence : start; /* A sequence cut short by the text's end. */
        end = past;
    }
    *run_from = start;
    *run_to = end;
    return LITRYN_OK;
}

/* True paragraph and hard-break edges suppress ordinary whitespace across
 * presentation wrappers. No wrapper text is copied. */
static litryn_result flush(builder *b, litryn_text_suppression edge)
{
    litryn_text_itemization *r = b->result;
    litryn_text_item *items = r->items.data;
    litryn_text_mapping *maps = r->mappings.data;
    litryn_text_suppression reason = edge;
    if (b->leading)
    {
        reason = b->after_break   ? LITRYN_TEXT_SUPPRESSION_HARD_BREAK
                 : b->after_tab   ? LITRYN_TEXT_SUPPRESSION_TAB
                 : b->after_fixed ? LITRYN_TEXT_SUPPRESSION_FIXED_SPACE
                                  : LITRYN_TEXT_SUPPRESSION_PARAGRAPH_START;
    }
    for (size_t i = b->pending; i < r->items.length; ++i)
    {
        litryn_text_item *item = &items[i];
        item->logical_start = r->bytes.length;
        item->suppression = reason;
        item->kind = reason == LITRYN_TEXT_SUPPRESSION_NONE ? LITRYN_TEXT_ITEM_ORDINARY_SPACE
                                                            : LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY;
        item->logical_length = reason == LITRYN_TEXT_SUPPRESSION_NONE ? 1 : 0;
        if (item->logical_length != 0)
        {
            const unsigned char space = ' ';
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_LOGICAL, 1));
            TRY(litryn_vector_append(&r->bytes, &space, 1));
        }
        for (size_t j = item->first_mapping - r->mapping_count;
             j < item->first_mapping - r->mapping_count + item->mapping_count; ++j)
        {
            maps[j].logical_start = item->logical_start;
            maps[j].logical_length = item->logical_length;
            maps[j].role = item->kind;
        }
    }
    b->pending = r->items.length;
    b->group = SIZE_MAX;
    return LITRYN_OK;
}

static litryn_result contribution(builder *b, const litryn_typography_fragment *fragment,
                                  litryn_authored_origin origin, litryn_text_item_kind kind,
                                  const unsigned char *bytes, size_t length)
{
    litryn_text_itemization *r = b->result;
    const bool ordinary = kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE;
    /* Ordinary spaces on either side of a tab merge into it (LANGUAGE §4), as at a break, and
     * likewise beside a fixed-width `\\space(kind)` (§8); the explicit `\\space` is one of them. */
    const bool tab = kind == LITRYN_TEXT_ITEM_TEXT && length == 1 && bytes[0] == '\t';
    const bool fixed = kind == LITRYN_TEXT_ITEM_TEXT && b->fixed_space;
    b->fixed_space = false;
    if (!ordinary)
    {
        TRY(flush(b, kind == LITRYN_TEXT_ITEM_HARD_BREAK ? LITRYN_TEXT_SUPPRESSION_HARD_BREAK
                     : tab                               ? LITRYN_TEXT_SUPPRESSION_TAB
                     : fixed                             ? LITRYN_TEXT_SUPPRESSION_FIXED_SPACE
                                                         : LITRYN_TEXT_SUPPRESSION_NONE));
    }
    size_t index = b->group;
    if (!ordinary || index == SIZE_MAX)
    {
        const litryn_text_item item = {.kind = kind,
                                       .logical_start = r->bytes.length,
                                       .logical_length = ordinary ? 0 : length,
                                       .context = fragment->context,
                                       .first_mapping = r->mapping_count + r->mappings.length};
        index = r->items.length;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
        TRY(litryn_vector_append(&r->items, &item, 1));
        if (ordinary)
        {
            b->group = index;
        }
    }
    litryn_text_item *item = &((litryn_text_item *)r->items.data)[index];
    const litryn_text_mapping map = {
        .owner = fragment->owner,
        .generated_start = fragment->owner.domain == LITRYN_FLOW_GENERATED ? origin.start : 0,
        .generated_length = fragment->owner.domain == LITRYN_FLOW_GENERATED ? origin.length : 0,
        .text = fragment->text,
        .fragment_index = fragment->fragment_index,
        .origin =
            fragment->owner.domain == LITRYN_FLOW_GENERATED ? (litryn_authored_origin){0} : origin,
        .context = fragment->context,
        .logical_start = item->logical_start,
        .logical_length = item->logical_length,
        .role = kind};
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&r->mappings, &map, 1));
    ++item->mapping_count;
    if (!ordinary)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_LOGICAL, length));
        TRY(litryn_vector_append(&r->bytes, bytes, length));
        b->after_break = kind == LITRYN_TEXT_ITEM_HARD_BREAK;
        b->after_tab = tab;
        b->after_fixed = fixed;
        b->leading = b->after_break || tab || fixed;
        b->pending = r->items.length;
    }
    return LITRYN_OK;
}

/* Merge only contiguous portions of the very same literal fragment. Source piece
 * boundaries are storage artifacts, not item or mapping boundaries. */
static litryn_result literal_chunk(builder *b, const litryn_typography_fragment *fragment,
                                   litryn_authored_origin origin, bool ordinary,
                                   const unsigned char *bytes)
{
    litryn_text_itemization *r = b->result;
    if (!ordinary && r->items.length != 0 && b->pending == r->items.length)
    {
        litryn_text_item *item = &((litryn_text_item *)r->items.data)[r->items.length - 1];
        litryn_text_mapping *map =
            &((litryn_text_mapping *)r->mappings.data)[r->mappings.length - 1];
        if (fragment->owner.domain == LITRYN_FLOW_AUTHORED &&
            map->owner.domain == LITRYN_FLOW_AUTHORED &&
            map->owner.occurrence == fragment->owner.occurrence &&
            item->kind == LITRYN_TEXT_ITEM_TEXT && item->mapping_count == 1 &&
            map->role == LITRYN_TEXT_ITEM_TEXT && map->context == fragment->context &&
            map->fragment_index == fragment->fragment_index &&
            map->origin.start + map->origin.length == origin.start)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_LOGICAL, origin.length));
            TRY(litryn_vector_append(&r->bytes, bytes, origin.length));
            item->logical_length += origin.length;
            map->logical_length += origin.length;
            map->origin.length += origin.length;
            return LITRYN_OK;
        }
    }
    if (ordinary && b->group != SIZE_MAX)
    {
        litryn_text_mapping *map =
            &((litryn_text_mapping *)r->mappings.data)[r->mappings.length - 1];
        if (fragment->owner.domain == LITRYN_FLOW_AUTHORED &&
            map->owner.domain == LITRYN_FLOW_AUTHORED &&
            map->owner.occurrence == fragment->owner.occurrence &&
            map->context == fragment->context && map->fragment_index == fragment->fragment_index &&
            map->origin.start + map->origin.length == origin.start)
        {
            map->origin.length += origin.length;
            return LITRYN_OK;
        }
    }
    return contribution(b, fragment, origin,
                        ordinary ? LITRYN_TEXT_ITEM_ORDINARY_SPACE : LITRYN_TEXT_ITEM_TEXT, bytes,
                        ordinary ? 0 : origin.length);
}

/* Byte classes of literal text. Ordinary display joins spaces and tabs into
 * collapsible separators; a literal group's payload also carries its line
 * endings as data, which ordinary display joins too, so it never splits a
 * paragraph. Inside \verb each space/tab is one exact space; inside \verbatim
 * each line ending is also one forced break. */
typedef enum literal_class
{
    LITERAL_TEXT = 0,
    LITERAL_ORDINARY,
    LITERAL_SPACE,
    LITERAL_BREAK,
    LITERAL_TAB /* Inside \\verbatim a tab is a tab, aligned by its paragraph's stops. */
} literal_class;

static literal_class classify(unsigned char byte, bool verbatim, litryn_typography_literal mode)
{
    if (byte == '\t' && verbatim && mode == LITRYN_TYPOGRAPHY_LITERAL_LISTING)
    {
        return LITERAL_TAB;
    }
    if (byte == ' ' || byte == '\t')
    {
        return verbatim && mode != LITRYN_TYPOGRAPHY_LITERAL_NONE ? LITERAL_SPACE
                                                                  : LITERAL_ORDINARY;
    }
    if (verbatim && (byte == '\n' || byte == '\r'))
    {
        return mode == LITRYN_TYPOGRAPHY_LITERAL_LISTING ? LITERAL_BREAK : LITERAL_ORDINARY;
    }
    return LITERAL_TEXT;
}

static bool indent_byte(unsigned char byte)
{
    return byte == ' ' || byte == '\t';
}

/* What \verbatim leaves unshown (LANGUAGE §12, "Verbatim"): the indentation its lines share,
 * the longest run of spaces and tabs, byte for byte, that begins every line holding anything else
 * (lines of only spaces and tabs lose as much of it as they hold), and a last line holding spaces
 * or tabs only, after a line ending, the closer's own indentation, with that line ending. `tail` is
 * where that line ending starts, or SIZE_MAX. The pass reads each payload byte once and the first
 * indented line's indentation once more per line, so its work stays within the main pass's. */
static litryn_result verbatim_shape(builder *b, const litryn_source *own,
                                    litryn_authored_origin origin, size_t *shared, size_t *tail)
{
    litryn_source_cursor cursor, reference = {0};
    TRY(litryn_source_cursor_seek(own, origin.start, &cursor));
    size_t common = SIZE_MAX; /* SIZE_MAX until a line holds something besides indentation. */
    size_t first = origin.start, line = origin.start, lead = 0, matched = 0;
    size_t line_break = SIZE_MAX;
    bool blank = true, after_cr = false;
    size_t position = origin.start, remaining = origin.length;
    while (remaining != 0)
    {
        const unsigned char *bytes;
        size_t count;
        if (!litryn_source_cursor_span(&cursor, &bytes, &count))
        {
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
        }
        count = count > remaining ? remaining : count;
        for (size_t i = 0; i < count; ++i, ++position)
        {
            const unsigned char byte = bytes[i];
            if (byte == '\n' || byte == '\r')
            {
                if (byte == '\r' || !after_cr)
                {
                    line_break = position;
                }
                after_cr = byte == '\r';
                line = position + 1;
                lead = matched = 0;
                blank = true;
                continue;
            }
            after_cr = false;
            if (blank && indent_byte(byte))
            {
                if (common != SIZE_MAX && matched == lead && lead < common)
                {
                    if (lead == 0)
                    {
                        TRY(litryn_source_cursor_seek(own, first, &reference));
                    }
                    const unsigned char *at;
                    size_t available;
                    if (!litryn_source_cursor_span(&reference, &at, &available))
                    {
                        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
                    }
                    if (at[0] == byte)
                    {
                        ++matched;
                        litryn_source_cursor_advance(&reference, 1);
                    }
                }
                ++lead;
                continue;
            }
            if (blank)
            {
                blank = false;
                if (common == SIZE_MAX)
                {
                    common = lead;
                    first = line;
                }
                else if (matched < common)
                {
                    common = matched;
                }
            }
        }
        litryn_source_cursor_advance(&cursor, count);
        remaining -= count;
    }
    *shared = common == SIZE_MAX ? 0 : common;
    *tail = blank && position != line ? line_break : SIZE_MAX;
    return LITRYN_OK;
}

/* A run of bytes no UTF-8 holds, as its stand-in (LANGUAGE "Problems and their stand-ins",
 * 3380): one U+FFFD mapped to the whole run, a mapping of its own that no text joins. */
static litryn_result replacement(builder *b, const litryn_typography_fragment *fragment,
                                 litryn_authored_origin run)
{
    static const unsigned char character[3] = {0xefu, 0xbfu, 0xbdu};
    TRY(contribution(b, fragment, run, LITRYN_TEXT_ITEM_TEXT, character, sizeof(character)));
    litryn_text_itemization *r = b->result;
    ((litryn_text_mapping *)r->mappings.data)[r->mappings.length - 1].role =
        LITRYN_TEXT_ITEM_MALFORMED;
    if (b->paragraph < r->paragraphs.length)
    {
        ((litryn_text_paragraph *)r->paragraphs.data)[b->paragraph].malformed = true;
    }
    return LITRYN_OK;
}

static litryn_result literal(builder *b, const litryn_typography_fragment *fragment)
{
    const bool verbatim = fragment->authored.kind == LITRYN_AUTHORED_TEXT_VERBATIM;
    litryn_typography_literal mode = LITRYN_TYPOGRAPHY_LITERAL_NONE;
    if (verbatim)
    {
        const litryn_typography_context *context =
            litryn_typography_context_at(b->result->typography, fragment->context);
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        mode = context->literal;
    }
    litryn_authored_origin origin = fragment->authored.origin;
    /* Its own file's bytes: an included file's text is never read at the main file's offsets. */
    const litryn_source *own =
        litryn_authored_result_origin_source(litryn_typography_authored(b->result->typography),
                                             &origin, b->result->source.id, b->source);
    if (!own)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    size_t shared = 0, tail = SIZE_MAX;
    if (verbatim && mode == LITRYN_TYPOGRAPHY_LITERAL_LISTING)
    {
        TRY(verbatim_shape(b, own, origin, &shared, &tail));
    }
    size_t skip = shared; /* Indentation still to leave unshown on this line. */
    litryn_source_cursor cursor;
    TRY(litryn_source_cursor_seek(own, origin.start, &cursor));
    size_t remaining = origin.length;
    const size_t past = origin.start + origin.length;
    size_t run_from, run_to, run_left = 0; /* The next run no UTF-8 holds; of it, what is left. */
    TRY(malformed_run(own, origin.start, past, &run_from, &run_to));
    bool carriage_return = false; /* A CRLF pair may straddle storage pieces. */
    while (remaining != 0)
    {
        const unsigned char *bytes;
        size_t count;
        if (!litryn_source_cursor_span(&cursor, &bytes, &count))
        {
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
        }
        if (count > remaining)
        {
            count = remaining;
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, count));
        ++b->report.work.source_spans;
        b->report.work.source_bytes += count;
        size_t start = 0;
        while (start < count)
        {
            if (run_left == 0 && origin.start == run_from)
            {
                litryn_authored_origin run = origin;
                run.length = run_to - run_from;
                TRY(replacement(b, fragment, run));
                carriage_return = false;
                skip = 0;
                run_left = run.length;
                TRY(malformed_run(own, run_to, past, &run_from, &run_to));
            }
            if (run_left != 0)
            {
                const size_t taken = count - start < run_left ? count - start : run_left;
                start += taken;
                origin.start += taken;
                run_left -= taken;
                continue;
            }
            if (origin.start >= tail || (skip != 0 && indent_byte(bytes[start])))
            {
                /* Unshown: suppressed ordinary space, so its bytes stay mapped. */
                size_t end = start;
                do
                {
                    skip -= origin.start + (end - start) < tail;
                    ++end;
                } while (end < count && origin.start + (end - start) < run_from &&
                         (origin.start + (end - start) >= tail ||
                          (skip != 0 && indent_byte(bytes[end]))));
                litryn_authored_origin part = origin;
                part.length = end - start;
                TRY(literal_chunk(b, fragment, part, true, bytes + start));
                carriage_return = false;
                origin.start += part.length;
                start = end;
                continue;
            }
            const literal_class kind = classify(bytes[start], verbatim, mode);
            skip = kind == LITERAL_BREAK ? shared : 0;
            size_t end = start;
            do
            {
                ++end;
            } while ((kind == LITERAL_TEXT || kind == LITERAL_ORDINARY) && end < count &&
                     origin.start + (end - start) < run_from &&
                     classify(bytes[end], verbatim, mode) == kind);
            litryn_authored_origin part = origin;
            part.length = end - start;
            if (kind == LITERAL_SPACE)
            {
                static const unsigned char space = ' ';
                TRY(contribution(b, fragment, part, LITRYN_TEXT_ITEM_EXPLICIT_SPACE, &space, 1));
            }
            else if (kind == LITERAL_TAB)
            {
                static const unsigned char tab = '\t';
                TRY(contribution(b, fragment, part, LITRYN_TEXT_ITEM_TEXT, &tab, 1));
            }
            else if (kind == LITERAL_BREAK && carriage_return && bytes[start] == '\n')
            {
                /* The LF of CRLF belongs to the break its CR started. */
                litryn_text_mapping *map =
                    &((litryn_text_mapping *)
                          b->result->mappings.data)[b->result->mappings.length - 1];
                map->origin.length += 1;
            }
            else if (kind == LITERAL_BREAK)
            {
                static const unsigned char newline = '\n';
                TRY(contribution(b, fragment, part, LITRYN_TEXT_ITEM_HARD_BREAK, &newline, 1));
            }
            else
            {
                TRY(literal_chunk(b, fragment, part, kind == LITERAL_ORDINARY, bytes + start));
            }
            carriage_return = kind == LITERAL_BREAK && bytes[start] == '\r';
            origin.start += part.length;
            start = end;
        }
        litryn_source_cursor_advance(&cursor, count);
        remaining -= count;
    }
    return LITRYN_OK;
}

static size_t scalar_bytes(litryn_u32 scalar, unsigned char bytes[4])
{
    if (scalar > 0x10ffffu || (scalar >= 0xd800u && scalar <= 0xdfffu))
    {
        return 0;
    }
    size_t count = scalar < 0x80u ? 1 : scalar < 0x800u ? 2 : scalar < 0x10000u ? 3 : 4;
    if (count == 1)
    {
        bytes[0] = (unsigned char)scalar;
    }
    else
    {
        for (size_t i = count - 1; i != 0; --i)
        {
            bytes[i] = (unsigned char)(0x80u | (scalar & 0x3fu));
            scalar >>= 6;
        }
        bytes[0] = (unsigned char)((count == 2 ? 0xc0u : count == 3 ? 0xe0u : 0xf0u) | scalar);
    }
    return count;
}

static litryn_result fragment_materialize(builder *b, const litryn_typography_fragment *fragment)
{
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    ++b->report.work.fragments;
    const litryn_authored_text_fragment atom = fragment->authored;
    if (!litryn_authored_result_origin_fits(litryn_typography_authored(b->result->typography),
                                            &atom.origin))
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    if (atom.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES ||
        atom.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
    {
        return literal(b, fragment);
    }
    unsigned char bytes[4];
    size_t count = scalar_bytes(atom.value, bytes);
    if (count == 0)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_UTF8);
    }
    litryn_text_item_kind kind;
    switch (atom.kind)
    {
        case LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION:
            kind = LITRYN_TEXT_ITEM_TEXT;
            break;
        case LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE:
            /* `\\space(kind)` is a fixed-width space: text that never stretches. `\\tab` is text
             * too, a U+0009 whose advance its line's stops decide. */
            kind = atom.value == ' ' ? LITRYN_TEXT_ITEM_EXPLICIT_SPACE : LITRYN_TEXT_ITEM_TEXT;
            b->fixed_space = atom.value != ' ' && atom.value != '\t';
            break;
        case LITRYN_AUTHORED_TEXT_HARD_BREAK:
            kind = LITRYN_TEXT_ITEM_HARD_BREAK;
            break;
        case LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE:
        case LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE:
            kind = LITRYN_TEXT_ITEM_ORDINARY_SPACE;
            break;
        default:
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    if ((kind == LITRYN_TEXT_ITEM_HARD_BREAK && atom.value != '\n') ||
        ((kind == LITRYN_TEXT_ITEM_EXPLICIT_SPACE || kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE) &&
         atom.value != ' '))
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    return contribution(b, fragment, atom.origin, kind, bytes, count);
}

static litryn_result end_paragraph(builder *b)
{
    if (b->paragraph == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    if (b->deferring)
    {
        bool kept = false;
        TRY(keep(b, &kept));
        if (kept)
        {
            b->deferring = b->keepable = b->replayable = b->lead = false;
            b->paragraph = SIZE_MAX;
            litryn_vector_clear(&b->log);
            litryn_vector_clear(&b->ends);
            litryn_vector_clear(&b->generated);
            return LITRYN_OK;
        }
        TRY(replay(b));
    }
    TRY(flush(b, LITRYN_TEXT_SUPPRESSION_PARAGRAPH_END));
    litryn_text_itemization *r = b->result;
    litryn_text_paragraph *p = &((litryn_text_paragraph *)r->paragraphs.data)[b->paragraph];
    p->logical_length = r->bytes.length - p->logical_start;
    p->item_count = r->item_count + r->items.length - p->first_item;
    p->mapping_count = r->mapping_count + r->mappings.length - p->first_mapping;
    b->paragraph = SIZE_MAX;
    if (p->logical_length == 0)
    {
        litryn_typography_paragraph_release(r->typography, p->paragraph_defaults);
        --r->paragraphs.length; /* Its records go with the next paragraph's chunk. */
        /* Its fragments, every one logged and at least one, stay in the log before the next
         * paragraph's, which then keeps its chunk as building them again would make it. */
        const size_t *ends = b->ends.data;
        b->lead = (b->keepable || b->replayable) &&
                  b->log.length > (b->ends.length ? ends[b->ends.length - 1] : 0);
        if (b->lead)
        {
            TRY(litryn_vector_append(&b->ends, &b->log.length, 1));
            b->lead_items = r->items.length;
            b->lead_mappings = r->mappings.length;
        }
        /* A break it took goes to the paragraph that is next after all. */
        b->pending_break = b->taken_break ? b->taken_break : b->pending_break;
        return LITRYN_OK;
    }
    if (p->paragraph_composition.placement == LITRYN_COMPOSITION_PLACE_PARTS)
    {
        /* Left, centre and right parts between tabs start at the start (LANGUAGE "Headers and
         * footers"). */
        const unsigned char *text = (const unsigned char *)r->bytes.data + p->logical_start;
        p->paragraph_composition.placement = memchr(text, '\t', p->logical_length)
                                                 ? LITRYN_COMPOSITION_PLACE_START
                                                 : LITRYN_COMPOSITION_PLACE_CENTER;
    }
    return chunk_close(b);
}

/* Whether context `at`, or one of its ancestors before `scope`, is `block`. */
static bool within_block(const builder *b, size_t at, size_t block, size_t scope)
{
    while (at != scope)
    {
        if (at == block)
        {
            return true;
        }
        const litryn_typography_context *c =
            litryn_typography_context_at(b->result->typography, at);
        if (!c || at == 0 || c->parent >= at)
        {
            return false;
        }
        at = c->parent;
    }
    return false;
}

/* Whether a paragraph beginning in `scope` goes on from the one before it (LANGUAGE §12): no
 * blank line, separator or heading came between, and the paragraph before ends a block that may
 * stand inside a paragraph, the outermost block between it and `scope`. `*lead` says whether text
 * of the same paragraph stands before that block, with nothing between: the paragraph this one
 * continues, for tags. */
static bool continues_after_block(const builder *b, size_t scope, bool *lead)
{
    *lead = false;
    const litryn_text_itemization *r = b->result;
    if (b->separated || !r->paragraphs.length || b->heading_level || b->list_marker)
    {
        return false;
    }
    const litryn_text_paragraph *paragraphs = r->paragraphs.data;
    const litryn_text_paragraph *before = &paragraphs[r->paragraphs.length - 1];
    const litryn_typography_context *outer = NULL;
    size_t block = SIZE_MAX;
    /* Each context's parent comes before it, so the walk ends. */
    for (size_t at = before->context;;)
    {
        if (at == scope)
        {
            break;
        }
        const litryn_typography_context *c = litryn_typography_context_at(r->typography, at);
        if (!c || at == 0 || c->parent >= at)
        {
            return false;
        }
        if (c->inner_block || c->paragraph_scope == at)
        {
            outer = c;
            block = at;
        }
        at = c->parent;
    }
    if (!outer || !outer->inner_block)
    {
        return false;
    }
    /* The block's own paragraphs run back to its first; the one before it is the lead. */
    size_t first = r->paragraphs.length - 1;
    while (first && within_block(b, paragraphs[first - 1].context, block, scope))
    {
        --first;
    }
    if (first && !paragraphs[first].separated_before)
    {
        const litryn_text_paragraph *text = &paragraphs[first - 1];
        const litryn_typography_context *c =
            litryn_typography_context_at(r->typography, text->context);
        *lead = c && c->paragraph_scope == scope && text->kind == LITRYN_TEXT_PARAGRAPH_TEXT &&
                !text->heading_level && !text->list_marker && !text->object;
    }
    return true;
}

/* Whether the paragraph beginning in `context` takes no first indent its scope inherits
 * (litryn_text_paragraph.unindented): walking back over the paragraphs before it, the contexts
 * each leaves before this one's are the elements that end between them. One whose `indent-after`
 * is false unindents it; one that is a figure or a footnote, a list's or note's marker, or an
 * anchored object's paragraph, is passed over; else the nearest paragraph is ordinary text before
 * it. None before it, or a note this one opens, makes it the first of its text. */
static bool unindented(const builder *b, size_t context)
{
    const litryn_typography_result *t = b->result->typography;
    const litryn_typography_context *own = litryn_typography_context_at(t, context);
    const litryn_typography_context *scope =
        own && own->paragraph_scope ? litryn_typography_context_at(t, own->paragraph_scope) : NULL;
    if (!own || (scope && scope->first_indent_own))
    {
        return false; /* Its own first indent stands. */
    }
    return litryn_text_flow_unindents(b, context);
}

bool litryn_text_flow_unindents(const builder *b, size_t context)
{
    const litryn_text_itemization *r = b->result;
    const litryn_typography_result *t = r->typography;
    const litryn_text_paragraph *paragraphs = r->paragraphs.data;
    for (size_t k = r->paragraphs.length; k-- > 0;)
    {
        const litryn_text_paragraph *p = &paragraphs[k];
        /* A marker belongs to the paragraph after it; an anchored object stands aside. */
        bool passed =
            p->list_marker || (p->object && (p->object_place & LITRYN_TYPOGRAPHY_OBJECT_ANCHORED));
        /* Each context's parent comes before it: the walk meets at their nearest common one. */
        size_t before = p->context, at = context;
        while (before != at)
        {
            const bool left = before > at;
            const litryn_typography_context *c =
                litryn_typography_context_at(t, left ? before : at);
            if (!c || c->parent >= (left ? before : at))
            {
                return false;
            }
            if (!left && c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
            {
                return true; /* The first paragraph of a footnote. */
            }
            if (left && c->unindent_next)
            {
                return true;
            }
            passed |= left && c->passed_over;
            if (left)
            {
                before = c->parent;
            }
            else
            {
                at = c->parent;
            }
        }
        if (!passed)
        {
            return false;
        }
    }
    return true;
}

/* The scope's paragraph block becomes `block`, held in place of the one it had. */
static void hold_scope(builder *b, const litryn_publishing_paragraph *block)
{
    litryn_typography_paragraph_hold(block);
    if (b->paragraph_defaults)
    {
        litryn_typography_paragraph_release(b->result->typography, b->paragraph_defaults);
    }
    b->paragraph_defaults = block;
}

/* A `\\break` before it (litryn_text_flow_break): its held block `*defaults` becomes a copy
 * whose own `break-before` is the break's, held in its place. `*written` says the break is the
 * `\\break`'s alone: the block's own `break-before` starts no page. */
static litryn_result take_break(builder *b, const litryn_publishing_paragraph **defaults,
                                bool *written)
{
    b->taken_break = b->pending_break;
    *written = false;
    if (!b->pending_break)
    {
        return LITRYN_OK;
    }
    *written = !(((*defaults)->specified & (1u << LITRYN_PUBLISHING_BREAK_BEFORE)) &&
                 (*defaults)->break_before >= 3);
    litryn_publishing_paragraph broken = **defaults;
    broken.break_before = b->pending_break;
    broken.specified |= 1u << LITRYN_PUBLISHING_BREAK_BEFORE;
    const litryn_publishing_paragraph *made = NULL;
    TRY(litryn_typography_paragraph_intern(b->result->typography, &broken, &made));
    litryn_typography_paragraph_release(b->result->typography, *defaults);
    *defaults = made;
    b->pending_break = 0;
    return LITRYN_OK;
}

litryn_result litryn_text_flow_break(builder *b, unsigned char transition)
{
    if (!transition || transition > 5)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(end_paragraph(b));
    b->separated = true;
    b->pending_break = transition;
    return LITRYN_OK;
}

static litryn_result begin_paragraph(builder *b)
{
    litryn_text_itemization *r = b->result;
    bool lead = false;
    const bool continues = continues_after_block(b, b->paragraph_scope, &lead);
    const bool separated = b->separated;
    b->separated = false;
    /* A continuation is no paragraph's start (LANGUAGE §12, "Paragraphs"): it takes neither its
     * style's drop cap nor its first-line style. */
    const litryn_publishing_paragraph *defaults =
        b->paragraph_defaults ? b->paragraph_defaults : &litryn_typography_no_paragraph;
    if (continues &&
        ((defaults->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) || defaults->drop_cap ||
         defaults->drop_cap_context || defaults->first_line_context))
    {
        litryn_publishing_paragraph continued = *defaults;
        continued.specified &= ~(1u << LITRYN_PUBLISHING_DROP_CAP);
        continued.drop_cap = 0;
        continued.drop_cap_context = 0;
        continued.first_line_context = 0;
        TRY(litryn_typography_paragraph_intern(r->typography, &continued, &defaults));
    }
    else
    {
        litryn_typography_paragraph_hold(defaults);
    }
    bool written = false;
    const litryn_result broken = take_break(b, &defaults, &written);
    if (broken != LITRYN_OK)
    {
        litryn_typography_paragraph_release(r->typography, defaults);
        return broken;
    }
    const litryn_text_paragraph paragraph = {
        .paragraph_defaults = defaults,
        .written_break = written,
        .continues = continues,
        .unindented = !continues && !b->list_marker && unindented(b, b->flow_context),
        .continues_lead = lead,
        .separated_before = separated,
        .paragraph_composition = b->paragraph_composition,
        .lone_placement = b->lone_placement,
        .heading_level = b->heading_level,
        .list_marker = b->list_marker,
        .identity = b->identity,
        .owner = b->flow_owner,
        .context = b->flow_context,
        .logical_start = r->bytes.length,
        .first_item = r->item_count + r->items.length,
        .first_mapping = r->mapping_count + r->mappings.length};
    b->paragraph = r->paragraphs.length;
    litryn_result status = litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&r->paragraphs, &paragraph, 1);
    }
    if (status != LITRYN_OK)
    {
        litryn_typography_paragraph_release(r->typography, defaults);
        return status;
    }
    b->leading = true;
    b->after_break = b->after_tab = b->after_fixed = b->fixed_space = false;
    /* Its chunk can be kept only if it holds this paragraph alone, or after it only the records
     * of the empty paragraphs whose fragments the log holds: then it is kept by being made again
     * from them all, never taken from the previous itemization. */
    const bool after_empty = b->lead && r->items.length == b->lead_items &&
                             r->mappings.length == b->lead_mappings &&
                             r->bytes.length == r->chunk_logical;
    b->lead = false;
    if (!after_empty)
    {
        litryn_vector_clear(&b->log);
        litryn_vector_clear(&b->ends);
        litryn_vector_clear(&b->generated);
        b->keepable = b->replayable =
            !r->items.length && !r->mappings.length && r->bytes.length == r->chunk_logical;
        b->charged = b->budget ? *b->budget : (litryn_flow_budget){0};
        b->worked = b->report.work;
    }
    b->deferring = b->keepable && !after_empty && b->previous && b->locate;
    return LITRYN_OK;
}

static litryn_result leave(builder *b, frame current)
{
    if (b->flow_context != 0 && current.children != current.expected_children)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INCOMPLETE_PARAGRAPH);
    }
    if (current.paragraph)
    {
        TRY(end_paragraph(b));
        b->flow_context = 0;
    }
    return LITRYN_OK;
}

static litryn_result build(builder *b, litryn_vector *stack)
{
    litryn_text_itemization *r = b->result;
    const litryn_authored_result *authored = litryn_typography_authored(r->typography);
    size_t fragment_index = 0;
    const size_t fragment_count = litryn_typography_fragment_count(r->typography);
    for (size_t i = 1; i < litryn_typography_context_count(r->typography); ++i)
    {
        /* Read in place: a context is about 1.7 KB, and every edit itemizes every one. */
        const litryn_typography_context *context = litryn_typography_context_at(r->typography, i);
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++b->report.work.contexts;
        while (stack->length != 0)
        {
            frame *top = &((frame *)stack->data)[stack->length - 1];
            if (top->context == context->parent)
            {
                ++top->children;
                break;
            }
            TRY(leave(b, *top));
            --stack->length;
        }
        if (context->parent >= i || (stack->length == 0 && context->parent != 0))
        {
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
        }
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(authored, context->owner, &info));
        frame current = {.context = i, .expected_children = info.child_count};
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            current.expected_children = 1; /* Typography proves the sole Style Content argument. */
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH && b->flow_context == 0)
        {
            b->identity = context->identity;
            b->flow_owner = context->owner;
            b->flow_context = i;
            current.paragraph = true;
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            TRY(end_paragraph(b));
        }
        TRY(litryn_text_flow_context(b, i));
        TRY(litryn_vector_append(stack, &current, 1));
        if (stack->length > b->report.work.stack_peak)
        {
            b->report.work.stack_peak = stack->length;
        }
        if (info.kind == LITRYN_AUTHORED_TEXT)
        {
            if (b->flow_context == 0)
            {
                return refuse(b, LITRYN_TEXT_ITEMIZE_INCOMPLETE_PARAGRAPH);
            }
            if (b->paragraph == SIZE_MAX)
            {
                TRY(begin_paragraph(b));
            }
            size_t count;
            TRY(litryn_authored_result_text_fragment_count(authored, context->owner, &count));
            for (size_t j = 0; j < count; ++j)
            {
                litryn_typography_fragment fragment;
                if (fragment_index == fragment_count)
                {
                    return refuse(b, LITRYN_TEXT_ITEMIZE_INCOMPLETE_PARAGRAPH);
                }
                TRY(litryn_typography_get_fragment(r->typography, fragment_index++, &fragment));
                if (fragment.context != i || fragment.fragment_index != j)
                {
                    return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
                }
                TRY(fragment_materialize(b, &fragment));
            }
        }
    }
    while (stack->length != 0)
    {
        TRY(leave(b, ((frame *)stack->data)[--stack->length]));
    }
    return fragment_index == fragment_count ? LITRYN_OK
                                            : refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
}

litryn_result litryn_text_itemize(litryn_allocator allocator, const litryn_source *source,
                                  litryn_source_id source_id,
                                  const litryn_typography_result *typography,
                                  litryn_text_itemize_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || source == NULL || typography == NULL ||
        out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_result *authored = litryn_typography_authored(typography);
    litryn_result status = litryn_authored_result_validate_source(authored, 0, source_id, source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_text_itemization *result = NULL;
    status = litryn_allocate(allocator, sizeof(*result), _Alignof(litryn_text_itemization),
                             (void **)&result);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *result = (litryn_text_itemization){.allocator = allocator,
                                        .chunk_allocator = allocator,
                                        .typography = typography,
                                        .has_source = true};
    litryn_held_names_init(&result->names, allocator);
    builder b = {.source = source,
                 .result = result,
                 .paragraph = SIZE_MAX,
                 .group = SIZE_MAX,
                 .report = {.outcome = LITRYN_TEXT_ITEMIZED}};
    litryn_vector stack = {0};
    status = litryn_typography_source(typography, &result->source);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->bytes, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->paragraphs, allocator, sizeof(litryn_text_paragraph),
                                    _Alignof(litryn_text_paragraph));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->items, allocator, sizeof(litryn_text_item),
                                    _Alignof(litryn_text_item));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->mappings, allocator, sizeof(litryn_text_mapping),
                                    _Alignof(litryn_text_mapping));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->boundaries, allocator, sizeof(litryn_text_boundary),
                                    _Alignof(litryn_text_boundary));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->chunks, allocator, sizeof(litryn_text_chunk_place),
                                    _Alignof(litryn_text_chunk_place));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->suppliers, allocator, sizeof(litryn_text_supplier),
                                    _Alignof(litryn_text_supplier));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->objects, allocator, sizeof(litryn_text_object),
                                    _Alignof(litryn_text_object));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->math_bytes, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&stack, allocator, sizeof(frame), _Alignof(frame));
    }
    if (status == LITRYN_OK)
    {
        status = build(&b, &stack);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TEXT_ITEMIZED)
    {
        status = chunk_trailing(result);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TEXT_ITEMIZED)
    {
        status = litryn_text_itemization_seal(result);
    }
    hold_scope(&b, &litryn_typography_no_paragraph);
    litryn_vector_destroy(&stack);
    b.report.work.paragraphs = result->paragraphs.length;
    b.report.work.items = result->item_count + result->items.length;
    b.report.work.mapping_pieces = result->mapping_count + result->mappings.length;
    b.report.work.logical_bytes = result->bytes.length;
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TEXT_ITEMIZED)
    {
        b.report.result = result;
    }
    else
    {
        litryn_text_itemization_destroy(result);
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    return status;
}

struct litryn_text_source_index
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector places, suppliers, spans;
};

static void places_release(litryn_vector *places)
{
    litryn_text_chunk_place *p = places->data;
    for (size_t i = 0; i < places->length; ++i)
    {
        chunk_release((litryn_text_chunk *)(void *)p[i].chunk);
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
    places_release(&x->places);
    litryn_vector_destroy(&x->suppliers);
    litryn_vector_destroy(&x->spans);
    litryn_deallocate(x->allocator, x, sizeof(*x), _Alignof(litryn_text_source_index));
}

bool litryn_text_source_index_made_with(const litryn_text_source_index *x, litryn_allocator a)
{
    return x && x->allocator.user == a.user && x->allocator.allocate == a.allocate &&
           x->allocator.deallocate == a.deallocate;
}

litryn_text_itemization_view litryn_text_source_index_view(const litryn_text_source_index *x)
{
    return (litryn_text_itemization_view){.chunks = x->places.data,
                                          .chunk_count = x->places.length,
                                          .suppliers = x->suppliers.data,
                                          .supplier_count = x->suppliers.length,
                                          .spans = x->spans.length ? x->spans.data : NULL,
                                          .span_count = x->spans.length};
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
    litryn_result made = order_spans(r);
    made = made == LITRYN_OK ? litryn_allocate(r->chunk_allocator, sizeof(*x),
                                               _Alignof(litryn_text_source_index), (void **)&x)
                             : made;
    if (made != LITRYN_OK)
    {
        litryn_vector_destroy(&r->spans);
        return made;
    }
    *x = (litryn_text_source_index){.allocator = r->chunk_allocator,
                                    .references = 1,
                                    .places = r->chunks,
                                    .suppliers = r->suppliers,
                                    .spans = r->spans};
    r->index = x;
    return LITRYN_OK;
}

size_t litryn_text_itemization_lasting_bytes(const litryn_text_itemization *r)
{
    return r->chunk_bytes + r->chunks.capacity * r->chunks.element_size +
           r->suppliers.capacity * r->suppliers.element_size +
           r->spans.capacity * r->spans.element_size +
           (r->index ? sizeof(litryn_text_source_index) : 0);
}

void litryn_text_itemization_destroy(litryn_text_itemization *result)
{
    if (result == NULL)
    {
        return;
    }
    litryn_vector_destroy(&result->bytes);
    litryn_vector_destroy(&result->paragraphs);
    litryn_vector_destroy(&result->items);
    litryn_vector_destroy(&result->mappings);
    litryn_vector_destroy(&result->boundaries);
    if (result->index)
    {
        litryn_text_source_index_drop(result->index);
    }
    else
    {
        places_release(&result->chunks);
        litryn_vector_destroy(&result->suppliers);
        litryn_vector_destroy(&result->spans);
    }
    litryn_vector_destroy(&result->objects);
    litryn_vector_destroy(&result->math_bytes);
    litryn_held_names_destroy(&result->names);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_text_itemization));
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
                                          .spans = result->spans.length ? result->spans.data : NULL,
                                          .span_count = result->spans.length,
                                          .suppliers = result->suppliers.data,
                                          .supplier_count = result->suppliers.length,
                                          .objects = result->objects.data,
                                          .object_count = result->objects.length,
                                          .math_bytes = result->math_bytes.data,
                                          .math_bytes_length = result->math_bytes.length,
                                          .chunk_allocator = result->chunk_allocator};
    return LITRYN_OK;
}

litryn_result litryn_text_flow_init(builder *b, litryn_allocator allocator,
                                    const litryn_typography_result *typography)
{
    litryn_text_itemization *r = NULL;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_text_itemization), (void **)&r));
    *r = (litryn_text_itemization){
        .allocator = allocator, .chunk_allocator = allocator, .typography = typography};
    litryn_held_names_init(&r->names, allocator);
    b->result = r;
    b->paragraph = b->group = SIZE_MAX;
    TRY(litryn_vector_init(&b->log, allocator, sizeof(litryn_typography_fragment),
                           _Alignof(litryn_typography_fragment)));
    TRY(litryn_vector_init(&b->ends, allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b->generated, allocator, 1, 1));
    if (litryn_typography_authored(typography) != NULL)
    {
        TRY(litryn_typography_source(typography, &r->source));
        r->has_source = true;
    }
    TRY(litryn_vector_init(&r->bytes, allocator, 1, 1));
    TRY(litryn_vector_init(&r->paragraphs, allocator, sizeof(litryn_text_paragraph),
                           _Alignof(litryn_text_paragraph)));
    TRY(litryn_vector_init(&r->items, allocator, sizeof(litryn_text_item),
                           _Alignof(litryn_text_item)));
    TRY(litryn_vector_init(&r->mappings, allocator, sizeof(litryn_text_mapping),
                           _Alignof(litryn_text_mapping)));
    TRY(litryn_vector_init(&r->boundaries, allocator, sizeof(litryn_text_boundary),
                           _Alignof(litryn_text_boundary)));
    TRY(litryn_vector_init(&r->chunks, allocator, sizeof(litryn_text_chunk_place),
                           _Alignof(litryn_text_chunk_place)));
    TRY(litryn_vector_init(&r->suppliers, allocator, sizeof(litryn_text_supplier),
                           _Alignof(litryn_text_supplier)));
    TRY(litryn_vector_init(&r->objects, allocator, sizeof(litryn_text_object),
                           _Alignof(litryn_text_object)));
    TRY(litryn_vector_init(&r->math_bytes, allocator, 1, 1));
    return LITRYN_OK;
}

litryn_result litryn_text_flow_fragment(builder *b, const litryn_typography_fragment *fragment)
{
    b->generated_lines = 0;
    b->generated_cr = false;
    if (b->paragraph == SIZE_MAX)
    {
        TRY(begin_paragraph(b));
    }
    const bool foreign = fragment->owner.domain != LITRYN_FLOW_AUTHORED &&
                         fragment->owner.domain != LITRYN_FLOW_SOURCE_TRIVIA;
    b->replayable &= !foreign; /* A generator's, which no log holds. */
    if (b->keepable && (fragment->authored.kind == LITRYN_AUTHORED_TEXT_VERBATIM || foreign))
    {
        b->keepable = false; /* Its records read the context's literal mode or a generator. */
        if (b->deferring)
        {
            TRY(replay(b));
        }
    }
    if (b->keepable || b->replayable)
    {
        TRY(litryn_vector_append(&b->log, fragment, 1));
    }
    return b->deferring ? LITRYN_OK : fragment_materialize(b, fragment);
}

static litryn_result scope_boundary(builder *b, litryn_text_boundary boundary, bool separates)
{
    if (b->inline_only)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INLINE_ONLY);
    }
    TRY(end_paragraph(b));
    b->separated |= separates;
    boundary.logical_offset = b->result->bytes.length;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->boundaries, &boundary, 1));
    b->generated_lines = 0;
    b->generated_cr = false;
    return LITRYN_OK;
}

litryn_result litryn_text_flow_boundary(builder *b, litryn_text_boundary boundary)
{
    return scope_boundary(b, boundary, true);
}

/* The builder in `context`'s paragraph scope. */
static void in_scope(builder *b, const litryn_typography_context *context)
{
    b->paragraph_scope = context->paragraph_scope;
    hold_scope(b, context->paragraph_defaults);
    b->paragraph_composition = context->paragraph_composition;
    b->lone_placement = context->lone_placement;
}

litryn_result litryn_text_flow_context(builder *b, size_t index)
{
    const litryn_typography_context *context =
        litryn_typography_context_at(b->result->typography, index);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (context->paragraph_scope != b->paragraph_scope)
    {
        if (b->heading_level)
        {
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
        }
        TRY(scope_boundary(b, (litryn_text_boundary){.owner = b->identity}, false));
        in_scope(b, context);
    }
    else if (!context->paragraph_scope)
    {
        /* Text in no paragraph scope takes the root's paragraph properties, the document
         * style's (LANGUAGE §6). */
        hold_scope(b, context->paragraph_defaults);
    }
    return LITRYN_OK;
}

litryn_result litryn_text_flow_rescope(builder *b, size_t index)
{
    const litryn_typography_context *context =
        litryn_typography_context_at(b->result->typography, index);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(end_paragraph(b));
    b->flow_context = index;
    if (context->paragraph_scope != b->paragraph_scope)
    {
        b->paragraph_scope = context->paragraph_scope;
        hold_scope(b, context->paragraph_defaults);
        b->paragraph_composition = context->paragraph_composition;
        b->lone_placement = context->lone_placement;
    }
    else if (!context->paragraph_scope)
    {
        hold_scope(b, context->paragraph_defaults);
    }
    return LITRYN_OK;
}

/* Zero closes the current heading. Boundaries have generated ownership, never
 * invented source offsets or authority. Ordinary paragraph quotas still apply. */
litryn_result litryn_text_flow_heading(builder *b, unsigned level)
{
    if (level > 6 || (level && b->heading_level) || (!level && !b->heading_level) || b->inline_only)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    TRY(litryn_text_flow_boundary(b, (litryn_text_boundary){.owner = b->identity}));
    if (level)
    {
        b->heading_first = b->result->paragraphs.length;
    }
    else
    {
        if (b->result->paragraphs.length != b->heading_first + 1)
        {
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
        }
        const litryn_text_paragraph *p =
            &((const litryn_text_paragraph *)b->result->paragraphs.data)[b->heading_first];
        if ((p->kind != LITRYN_TEXT_PARAGRAPH_TEXT && !p->transient) ||
            p->heading_level != b->heading_level)
        {
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
        }
    }
    b->heading_level = level;
    return LITRYN_OK;
}

/* Generated bytes whose origins start at base within the whole generated text; unless `logged`
 * (generated_logged), no log holds them. */
static litryn_result generated_at(builder *b, const litryn_typography_fragment *fragment,
                                  const unsigned char *bytes, size_t length, size_t base,
                                  bool logged)
{
    if (b->deferring)
    {
        TRY(replay(b));
    }
    b->keepable = false;
    b->replayable &= logged;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, length));
    /* doc.verb's and doc.verbatim's text is literal, as a literal group's (classify): each space
     * one exact space, and in a listing each tab a tab and each line ending a forced break. A
     * Lua string has no closer, so all of its bytes show: no shared indentation is left unshown. */
    const litryn_typography_context *context =
        litryn_typography_context_at(b->result->typography, fragment->context);
    const litryn_typography_literal mode =
        context ? context->literal : LITRYN_TYPOGRAPHY_LITERAL_NONE;
    size_t at = 0;
    while (at < length)
    {
        const unsigned char c = bytes[at];
        if ((c < 32 && c != '\t' && c != '\n' && c != '\r') || c == 127)
        {
            return refuse(b, LITRYN_TEXT_ITEMIZE_UNSUPPORTED_GENERATED_TEXT);
        }
        const literal_class kind =
            mode == LITRYN_TYPOGRAPHY_LITERAL_NONE ? LITERAL_TEXT : classify(c, true, mode);
        if (kind == LITERAL_SPACE || kind == LITERAL_TAB || kind == LITERAL_BREAK)
        {
            static const unsigned char space = ' ', tab = '\t', newline = '\n';
            const size_t end = at + 1 + (c == '\r' && at + 1 < length && bytes[at + 1] == '\n');
            if (b->paragraph == SIZE_MAX)
            {
                TRY(begin_paragraph(b));
                b->keepable = b->deferring = false;
                b->replayable &= logged;
            }
            const litryn_authored_origin range = {.start = base + at, .length = end - at};
            TRY(contribution(b, fragment, range,
                             kind == LITERAL_SPACE ? LITRYN_TEXT_ITEM_EXPLICIT_SPACE
                             : kind == LITERAL_TAB ? LITRYN_TEXT_ITEM_TEXT
                                                   : LITRYN_TEXT_ITEM_HARD_BREAK,
                             kind == LITERAL_SPACE ? &space
                             : kind == LITERAL_TAB ? &tab
                                                   : &newline,
                             1));
            b->generated_lines = 0;
            b->generated_cr = false;
            at = end;
            continue;
        }
        const bool ordinary = c == ' ' || c == '\t' || c == '\n' || c == '\r';
        size_t end = at + 1;
        if (!ordinary)
        {
            b->generated_lines = 0;
            b->generated_cr = false;
            while (end < length && bytes[end] > 32 && bytes[end] != 127)
            {
                ++end;
            }
        }
        else if ((c == '\r' || c == '\n') && mode == LITRYN_TYPOGRAPHY_LITERAL_NONE)
        {
            if (!(b->generated_cr && c == '\n'))
            {
                ++b->generated_lines;
            }
            b->generated_cr = c == '\r';
            if (b->generated_lines >= 2)
            {
                TRY(litryn_text_flow_boundary(b,
                                              (litryn_text_boundary){.owner = fragment->owner,
                                                                     .generated_start = base + at,
                                                                     .generated_length = 1}));
                b->generated_lines = 2;
                b->generated_cr = c == '\r';
                at = end;
                continue;
            }
        }
        else
        {
            b->generated_cr = false;
        }
        if (b->paragraph == SIZE_MAX)
        {
            TRY(begin_paragraph(b));
            b->keepable = b->deferring = false; /* Generated: no identity survives evaluations. */
            b->replayable &= logged;
        }
        const litryn_authored_origin range = {.start = base + at, .length = end - at};
        TRY(contribution(b, fragment, range,
                         ordinary ? LITRYN_TEXT_ITEM_ORDINARY_SPACE : LITRYN_TEXT_ITEM_TEXT,
                         bytes + at, ordinary ? 0 : end - at));
        at = end;
    }
    return LITRYN_OK;
}

litryn_result litryn_text_flow_generated_space(builder *b,
                                               const litryn_typography_fragment *fragment,
                                               litryn_u32 scalar, const unsigned char *kind_name,
                                               size_t kind_length)
{
    if (kind_name)
    {
        scalar = litryn_space_kind_scalar(kind_name, kind_length);
    }
    if (b->deferring)
    {
        TRY(replay(b));
    }
    b->keepable = b->replayable = false;
    unsigned char bytes[4];
    const size_t count = scalar_bytes(scalar, bytes);
    if (count == 0 || (scalar != '\n' && !litryn_space_scalar_valid(scalar)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, count));
    if (b->paragraph == SIZE_MAX)
    {
        TRY(begin_paragraph(b));
        b->keepable = b->replayable = b->deferring = false;
    }
    /* As the source atom (fragment): `\\space` an explicit space, a kind's fixed-width text. */
    const litryn_text_item_kind kind = scalar == '\n'  ? LITRYN_TEXT_ITEM_HARD_BREAK
                                       : scalar == ' ' ? LITRYN_TEXT_ITEM_EXPLICIT_SPACE
                                                       : LITRYN_TEXT_ITEM_TEXT;
    b->fixed_space = kind == LITRYN_TEXT_ITEM_TEXT && scalar != '\t';
    b->generated_lines = 0;
    b->generated_cr = false;
    return contribution(b, fragment, (litryn_authored_origin){.start = 0, .length = 0}, kind, bytes,
                        count);
}

litryn_result litryn_text_flow_generated(builder *b, const litryn_typography_fragment *fragment,
                                         const unsigned char *bytes, size_t length)
{
    return generated_at(b, fragment, bytes, length, 0, false);
}

/* Generated text without title, tab or line ending, logged while the open paragraph's chunk can be
 * made again (litryn_text_chunk.replayable): its bytes, and itself with its origin their place
 * among them. */
static litryn_result generated_plain(builder *b, const litryn_typography_fragment *fragment,
                                     const unsigned char *bytes, size_t length)
{
    TRY(generated_at(b, fragment, bytes, length, 0, true));
    if (!b->replayable)
    {
        return LITRYN_OK;
    }
    litryn_typography_fragment logged = *fragment;
    logged.authored.origin =
        (litryn_authored_origin){.start = b->generated.length, .length = length};
    TRY(litryn_vector_reserve(&b->log, b->log.length + 1));
    TRY(litryn_vector_append(&b->generated, bytes, length));
    return litryn_vector_append(&b->log, &logged, 1);
}

litryn_result litryn_text_flow_generated_title(builder *b,
                                               const litryn_typography_fragment *fragment,
                                               const unsigned char *bytes, size_t length,
                                               size_t title)
{
    if (title >= length && length && !memchr(bytes, '\t', length) && !memchr(bytes, '\n', length) &&
        !memchr(bytes, '\r', length))
    {
        return generated_plain(b, fragment, bytes, length);
    }
    size_t at = title < length ? title : length;
    /* Its label's `{tab}` is a tab, set at the paragraph's next stop (LANGUAGE §8), where in
     * other generated text a tab is a space. */
    size_t from = 0;
    do
    {
        const unsigned char *tab = memchr(bytes + from, '\t', at - from);
        const size_t end = tab ? (size_t)(tab - bytes) : at;
        TRY(generated_at(b, fragment, bytes + from, end - from, from, false));
        if (tab)
        {
            static const unsigned char character = '\t';
            if (b->paragraph == SIZE_MAX)
            {
                TRY(begin_paragraph(b));
                b->keepable = b->deferring = false;
            }
            TRY(contribution(b, fragment, (litryn_authored_origin){.start = end, .length = 1},
                             LITRYN_TEXT_ITEM_TEXT, &character, 1));
        }
        from = end + (tab != NULL);
    } while (from < at);
    while (at < length)
    {
        const unsigned char *open = memchr(bytes + at, LITRYN_SEMANTIC_MATH_OPEN, length - at);
        const size_t text_end = open ? (size_t)(open - bytes) : length;
        TRY(generated_at(b, fragment, bytes + at, text_end - at, at, false));
        if (!open)
        {
            break;
        }
        const unsigned char *close =
            memchr(open + 1, LITRYN_SEMANTIC_MATH_CLOSE, length - text_end - 1);
        if (!close)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Titles mark maths whole. */
        }
        /* The maths as its heading or caption sets it: one object of its line, typeset again. */
        const size_t start = text_end + 1, end = (size_t)(close - bytes);
        const litryn_text_object object = {.math = true};
        TRY(litryn_text_flow_inline_object(
            b, fragment, (litryn_authored_origin){.start = start, .length = end - start}, &object,
            bytes + start, end - start));
        at = end + 1;
    }
    return LITRYN_OK;
}

static litryn_result empty_paragraph(builder *b, litryn_flow_owner identity,
                                     litryn_authored_handle marker, size_t context,
                                     litryn_authored_origin origin)
{
    /* A generated figure holds this place with no source, and so no marker or target of any kind.
     */
    const bool generated = identity.domain == LITRYN_FLOW_GENERATED &&
                           !litryn_authored_handle_is_valid(marker) && !origin.length;
    if (identity.occurrence == SIZE_MAX ||
        context >= litryn_typography_context_count(b->result->typography) ||
        (!generated &&
         (identity.domain != LITRYN_FLOW_AUTHORED || !litryn_authored_handle_is_valid(marker) ||
          !origin.length || origin.role != LITRYN_AUTHORED_ORIGIN_WHOLE || !b->result->has_source ||
          !litryn_authored_result_origin_fits(litryn_typography_authored(b->result->typography),
                                              &origin))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->inline_only)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INLINE_ONLY);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_EMPTY, 1));
    TRY(end_paragraph(b));
    const litryn_publishing_paragraph *defaults =
        b->paragraph_defaults ? b->paragraph_defaults : &litryn_typography_no_paragraph;
    litryn_typography_paragraph_hold(defaults);
    bool written = false;
    const litryn_result broken = take_break(b, &defaults, &written);
    if (broken != LITRYN_OK)
    {
        litryn_typography_paragraph_release(b->result->typography, defaults);
        return broken;
    }
    const litryn_text_paragraph p = {.paragraph_defaults = defaults,
                                     .written_break = written,
                                     .paragraph_composition = b->paragraph_composition,
                                     .lone_placement = b->lone_placement,
                                     .identity = identity,
                                     .owner = marker,
                                     .context = context,
                                     .logical_start = b->result->bytes.length,
                                     .first_item = b->result->item_count + b->result->items.length,
                                     .first_mapping =
                                         b->result->mapping_count + b->result->mappings.length,
                                     .kind = LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY,
                                     .marker_origin = origin};
    litryn_result status = litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&b->result->paragraphs, &p, 1);
    }
    if (status != LITRYN_OK)
    {
        litryn_typography_paragraph_release(b->result->typography, defaults);
        return status;
    }
    b->generated_lines = 0;
    b->generated_cr = false;
    return chunk_close(b);
}

litryn_result litryn_text_flow_persistent_empty(builder *b, litryn_flow_owner identity,
                                                litryn_authored_handle marker, size_t context,
                                                litryn_authored_origin origin)
{
    return empty_paragraph(b, identity, marker, context, origin);
}

litryn_text_flow_mark litryn_text_flow_mark_body(const builder *b)
{
    return (litryn_text_flow_mark){.paragraphs = b->result->paragraphs.length,
                                   .bytes = b->result->bytes.length,
                                   .open = b->paragraph != SIZE_MAX};
}

bool litryn_text_flow_body_empty(const builder *b, litryn_text_flow_mark mark)
{
    const litryn_text_itemization *r = b->result;
    const litryn_text_paragraph *label =
        mark.open && mark.paragraphs
            ? &((const litryn_text_paragraph *)r->paragraphs.data)[mark.paragraphs - 1]
            : NULL;
    if (r->bytes.length != mark.bytes || (label && label->transient && label->marker_origin.length))
    {
        return false; /* An empty paragraph's marker stands after its label. */
    }
    if (r->paragraphs.length == mark.paragraphs)
    {
        return true;
    }
    /* The body's own paragraph, open and holding only spaces: it goes at its end. */
    if (r->paragraphs.length != mark.paragraphs + 1 || b->paragraph != mark.paragraphs)
    {
        return false;
    }
    const litryn_typography_fragment *fs = b->log.data;
    for (size_t i = 0; b->deferring && i < b->log.length; ++i)
    {
        if (fs[i].authored.kind != LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_text_flow_empty_body(builder *b, litryn_text_flow_mark mark,
                                          litryn_flow_owner identity, litryn_authored_handle body,
                                          size_t context, litryn_authored_origin origin)
{
    litryn_text_itemization *r = b->result;
    if (identity.occurrence == SIZE_MAX || identity.domain != LITRYN_FLOW_AUTHORED ||
        context >= litryn_typography_context_count(r->typography) ||
        !litryn_authored_handle_is_valid(body) ||
        (origin.length && (!mark.open || !mark.paragraphs || b->paragraph == SIZE_MAX)) ||
        origin.role != LITRYN_AUTHORED_ORIGIN_WHOLE || !r->has_source ||
        !litryn_authored_result_origin_fits(litryn_typography_authored(r->typography), &origin) ||
        !litryn_text_flow_body_empty(b, mark))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->inline_only)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INLINE_ONLY);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_EMPTY, 1));
    const bool labelled = mark.open && mark.paragraphs;
    if (!labelled)
    {
        TRY(end_paragraph(b)); /* One of collapsed spaces goes. */
        TRY(begin_paragraph(b));
        b->keepable = b->deferring = false;
    }
    else if (b->paragraph != SIZE_MAX)
    {
        /* The space after the number or label stands before the first letter. */
        TRY(flush(b, LITRYN_TEXT_SUPPRESSION_NONE));
    }
    b->replayable = false;
    litryn_text_paragraph *p =
        &((litryn_text_paragraph *)r->paragraphs.data)[r->paragraphs.length - 1];
    p->identity = identity;
    p->owner = body;
    p->marker_origin = origin;
    p->transient = true;
    if (labelled)
    {
        return origin.length ? end_paragraph(b) : LITRYN_OK;
    }
    p->context = context;
    p->kind = LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY;
    b->paragraph = SIZE_MAX;
    b->generated_lines = 0;
    b->generated_cr = false;
    return chunk_close(b);
}

litryn_result litryn_text_flow_marker(builder *b, const litryn_typography_fragment *fragment,
                                      const unsigned char *bytes, size_t length)
{
    TRY(end_paragraph(b));
    const litryn_publishing_paragraph *defaults = b->paragraph_defaults;
    b->paragraph_defaults = &litryn_typography_no_paragraph;
    b->list_marker = true;
    const litryn_result status = litryn_text_flow_generated(b, fragment, bytes, length);
    b->paragraph_defaults = defaults;
    TRY(status);
    TRY(end_paragraph(b));
    b->list_marker = false;
    return LITRYN_OK;
}

litryn_result litryn_text_flow_object(builder *b, litryn_flow_owner identity,
                                      litryn_authored_handle owner, size_t context,
                                      litryn_authored_origin origin, litryn_quantity_length width,
                                      litryn_quantity_length height, const char *resource,
                                      const unsigned char *digest, bool artwork, bool sized,
                                      unsigned fit, unsigned align, bool clip, unsigned place,
                                      const litryn_quantity_length *nudge,
                                      const litryn_publishing_wrap *wrap)
{
    TRY(litryn_text_flow_persistent_empty(b, identity, owner, context, origin));
    litryn_text_paragraph *p =
        &((litryn_text_paragraph *)b->result->paragraphs.data)[b->result->paragraphs.length - 1];
    p->object = true;
    p->object_width = width;
    p->object_height = height;
    TRY(litryn_held_names_copy(&b->result->names, artwork ? resource : NULL, &p->object_resource));
    memcpy(p->object_digest, digest, sizeof(p->object_digest));
    p->object_artwork = artwork;
    p->object_sized = sized;
    p->object_fit = (unsigned char)fit;
    p->object_align = (unsigned char)align;
    p->object_clip = clip;
    p->object_place = (unsigned short)place;
    /* Its `x` and `y` nudge, none when NULL. */
    p->object_nudged = nudge != NULL;
    if (nudge)
    {
        p->object_nudge[0] = nudge[0];
        p->object_nudge[1] = nudge[1];
    }
    p->object_wrap = wrap ? *wrap : (litryn_publishing_wrap){0};
    return LITRYN_OK;
}

litryn_result litryn_text_flow_holds_text(builder *b, bool *out)
{
    *out = false;
    if (b->paragraph == SIZE_MAX || b->paragraph >= b->result->paragraphs.length)
    {
        return LITRYN_OK;
    }
    /* Its logged fragments built first, as the object after them builds them (no chunk keeps a
     * paragraph holding an object). */
    if (b->deferring)
    {
        TRY(replay(b));
    }
    const litryn_text_paragraph *p =
        &((const litryn_text_paragraph *)b->result->paragraphs.data)[b->paragraph];
    *out = b->result->bytes.length > p->logical_start;
    return LITRYN_OK;
}

litryn_result litryn_text_flow_inline_object(builder *b, const litryn_typography_fragment *fragment,
                                             litryn_authored_origin origin,
                                             const litryn_text_object *object,
                                             const unsigned char *math, size_t math_length)
{
    if (b->deferring)
    {
        TRY(replay(b));
    }
    b->generated_lines = 0;
    b->generated_cr = false;
    if (b->paragraph == SIZE_MAX)
    {
        TRY(begin_paragraph(b));
    }
    /* Its records name no fragment a later walk could check, and its values are no record's. */
    b->keepable = b->replayable = b->deferring = false;
    static const unsigned char replacement[] = {0xEF, 0xBF, 0xBC}; /* U+FFFC */
    litryn_text_object record = *object;
    record.math_breaks = 0;
    TRY(litryn_held_names_copy(&b->result->names, record.artwork ? record.resource : NULL,
                               &record.resource));
    if (record.math && !record.display)
    {
        /* Inline maths breaks where TeX breaks it: a U+FFFC per piece and per space between two
         * (math_parse.h), one item. Notation a parse refuses is refused where it is set. */
        static const unsigned char none[1] = {0};
        litryn_math_tree tree = {0};
        litryn_math_parse_report parsed = {0};
        TRY(litryn_math_parse(b->result->allocator, math_length ? math : none, math_length, false,
                              &tree, &parsed));
        litryn_result s =
            parsed.problem == LITRYN_MATH_PARSED
                ? litryn_math_breaks(b->result->allocator, &tree, false, NULL, &record.math_breaks)
                : LITRYN_OK;
        litryn_math_tree_destroy(&tree);
        TRY(s);
    }
    const size_t length = litryn_text_object_length(&record);
    unsigned char held[3 * 15];
    unsigned char *bytes = held;
    if (length > sizeof(held))
    {
        TRY(litryn_allocate(b->result->allocator, length, 1, (void **)&bytes));
    }
    for (size_t i = 0; i < length; i += sizeof(replacement))
    {
        memcpy(bytes + i, replacement, sizeof(replacement));
    }
    const litryn_result made =
        contribution(b, fragment, origin, LITRYN_TEXT_ITEM_OBJECT, bytes, length);
    if (bytes != held)
    {
        litryn_deallocate(b->result->allocator, bytes, length, 1);
    }
    TRY(made);
    record.logical_start = b->result->bytes.length - length; /* After a space. */
    if (record.math)
    {
        /* Its face's family, as its context resolved `math-font` (LANGUAGE §6). */
        const litryn_typography_context *context =
            litryn_typography_context_at(b->result->typography, fragment->context);
        const char *family = NULL;
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_typography_get_text(b->result->typography, context->values->math_font, &family));
        record.math_start = b->result->math_bytes.length;
        record.math_length = math_length;
        record.math_family_length = context->values->math_font.length;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, math_length));
        TRY(litryn_vector_append(&b->result->math_bytes, math, math_length));
        if (record.math_family_length)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, record.math_family_length));
            TRY(litryn_vector_append(&b->result->math_bytes, family, record.math_family_length));
        }
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&b->result->objects, &record, 1);
}

litryn_result litryn_text_flow_generated_paragraph(builder *b,
                                                   const litryn_typography_fragment *fragment,
                                                   const unsigned char *bytes, size_t length,
                                                   size_t title)
{
    TRY(end_paragraph(b));
    TRY(litryn_text_flow_generated_title(b, fragment, bytes, length, title));
    b->replayable = false; /* A generated paragraph of its own: no item made it again. */
    return end_paragraph(b);
}

litryn_result litryn_text_flow_generated_tabbed(builder *b,
                                                const litryn_typography_fragment *fragment,
                                                const unsigned char *before, size_t n, size_t title,
                                                const unsigned char *after, size_t m)
{
    TRY(end_paragraph(b));
    TRY(litryn_text_flow_generated_title(b, fragment, before, n, title));
    static const unsigned char tab = '\t';
    if (b->paragraph == SIZE_MAX)
    {
        TRY(begin_paragraph(b));
        b->keepable = b->deferring = false;
    }
    b->replayable = false;
    TRY(contribution(b, fragment, (litryn_authored_origin){.start = n, .length = 0},
                     LITRYN_TEXT_ITEM_TEXT, &tab, 1));
    TRY(litryn_text_flow_generated(b, fragment, after, m));
    return end_paragraph(b);
}

litryn_result litryn_text_flow_equation(builder *b, const litryn_typography_fragment *generated,
                                        const litryn_typography_fragment *maths,
                                        litryn_authored_origin origin,
                                        const unsigned char *notation, size_t length,
                                        const unsigned char *number, size_t number_length,
                                        bool at_start)
{
    TRY(end_paragraph(b));
    static const unsigned char tab = '\t';
    TRY(begin_paragraph(b));
    b->keepable = b->replayable = b->deferring = false;
    if (!at_start)
    {
        TRY(contribution(b, generated, (litryn_authored_origin){0}, LITRYN_TEXT_ITEM_TEXT, &tab,
                         1));
    }
    const litryn_text_object object = {.math = true, .display = true};
    TRY(litryn_text_flow_inline_object(b, maths, origin, &object, notation, length));
    if (number_length)
    {
        TRY(contribution(b, generated, (litryn_authored_origin){.start = 1}, LITRYN_TEXT_ITEM_TEXT,
                         &tab, 1));
        TRY(litryn_text_flow_generated(b, generated, number, number_length));
    }
    return end_paragraph(b);
}

litryn_result litryn_text_flow_finish(builder *b)
{
    TRY(end_paragraph(b));
    TRY(chunk_trailing(b->result));
    hold_scope(b, &litryn_typography_no_paragraph);
    return LITRYN_OK;
}

static litryn_result paragraph_alone(builder *b, const litryn_typography_fragment *fragments,
                                     const bool *ends, size_t count, const unsigned char *generated)
{
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_typography_fragment *f = &fragments[i];
        if (f->owner.domain == LITRYN_FLOW_GENERATED)
        {
            if (!generated || !f->authored.origin.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(generated_plain(b, f, generated + f->authored.origin.start,
                                f->authored.origin.length));
        }
        else
        {
            TRY(litryn_text_flow_fragment(b, f));
        }
        if (ends && ends[i])
        {
            TRY(end_paragraph(b));
            if (b->result->paragraphs.length)
            {
                /* It held something: the fragments make no paragraph of their own. */
                return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
            }
        }
    }
    return end_paragraph(b);
}

/* A builder's one paragraph, made alone (paragraph_alone, generated_alone), as *out: NULL when it
 * made none or was refused. */
static litryn_result alone_made(builder *b, litryn_result status,
                                const litryn_typography_result *typography,
                                litryn_text_itemization **out)
{
    litryn_vector_destroy(&b->log);
    litryn_vector_destroy(&b->ends);
    litryn_vector_destroy(&b->generated);
    if (b->paragraph_defaults)
    {
        litryn_typography_paragraph_release(typography, b->paragraph_defaults);
    }
    const bool made = status == LITRYN_OK && b->report.outcome == LITRYN_TEXT_ITEMIZED &&
                      b->result->paragraphs.length == 1 && b->result->chunks.length == 1;
    if (!made)
    {
        litryn_text_itemization_destroy(b->result);
        *out = NULL;
        return status;
    }
    *out = b->result;
    return LITRYN_OK;
}

litryn_result
litryn_text_flow_paragraph(litryn_allocator allocator, const litryn_typography_result *typography,
                           const litryn_source *source, const litryn_typography_fragment *fragments,
                           const bool *ends, size_t count, const unsigned char *generated,
                           litryn_text_locate_fn locate, void *locate_user, litryn_allocator chunks,
                           litryn_flow_budget *budget, litryn_text_itemization **out)
{
    builder b = {.source = source, .budget = budget, .locate = locate, .locate_user = locate_user};
    litryn_result status = litryn_text_flow_init(&b, allocator, typography);
    if (status == LITRYN_OK)
    {
        status = litryn_text_itemization_lasting(b.result, chunks);
    }
    if (status == LITRYN_OK)
    {
        status = paragraph_alone(&b, fragments, ends, count, generated);
    }
    return alone_made(&b, status, typography, out);
}

litryn_result litryn_text_flow_generated_alone(
    litryn_allocator allocator, const litryn_typography_result *typography,
    const litryn_source *source, size_t context, const litryn_typography_fragment *fragment,
    const unsigned char *line, size_t length, size_t title, const unsigned char *after,
    size_t after_length, litryn_allocator chunks, litryn_flow_budget *budget,
    litryn_text_itemization **out)
{
    builder b = {.source = source, .budget = budget};
    litryn_result status = litryn_text_flow_init(&b, allocator, typography);
    if (status == LITRYN_OK)
    {
        b.result->chunk_allocator = chunks;
        /* Begun in its context's scope, as after the paragraph before it in that scope. */
        const litryn_typography_context *in =
            litryn_typography_context_at(typography, fragment->context);
        if (!in)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            in_scope(&b, in);
            b.flow_context = context;
        }
    }
    if (status == LITRYN_OK)
    {
        status = after ? litryn_text_flow_generated_tabbed(&b, fragment, line, length, title, after,
                                                           after_length)
                       : litryn_text_flow_generated_paragraph(&b, fragment, line, length, title);
    }
    return alone_made(&b, status, typography, out);
}

static bool same_rational(litryn_quantity_rational a, litryn_quantity_rational b)
{
    return a.numerator == b.numerator && a.denominator == b.denominator && a.negative == b.negative;
}

static bool same_length(litryn_quantity_length a, litryn_quantity_length b)
{
    return same_rational(a.absolute, b.absolute) && same_rational(a.em, b.em);
}

/* Two wraps alike: their kind, side and gap, never where they are written. */
static bool same_wrap(const litryn_publishing_wrap *a, const litryn_publishing_wrap *b)
{
    if (a->kind != b->kind || a->side != b->side || a->gap.set != b->gap.set)
    {
        return false;
    }
    for (size_t e = 0; e < 6; ++e)
    {
        if (((a->gap.set >> e) & 1u) && !same_length(a->gap.v[e], b->gap.v[e]))
        {
            return false;
        }
    }
    return true;
}

bool litryn_text_objects_equal(const litryn_text_itemization_view *a,
                               const litryn_text_itemization_view *b)
{
    const litryn_text_itemization_view x = *a;
    const litryn_text_itemization_view y = *b;
    if (x.object_count != y.object_count)
    {
        return false;
    }
    for (size_t i = 0; i < x.object_count; ++i)
    {
        const litryn_text_object *o = &x.objects[i];
        const litryn_text_object *q = &y.objects[i];
        if (o->logical_start != q->logical_start || !same_length(o->width, q->width) ||
            !same_length(o->height, q->height) || strcmp(o->resource, q->resource) ||
            memcmp(o->digest, q->digest, sizeof(o->digest)) || o->artwork != q->artwork ||
            o->sized != q->sized || o->fit != q->fit || o->align != q->align ||
            o->clip != q->clip || o->math != q->math || o->margin != q->margin ||
            o->nudged != q->nudged || !same_wrap(&o->wrap, &q->wrap) ||
            (o->nudged &&
             (!same_length(o->nudge[0], q->nudge[0]) || !same_length(o->nudge[1], q->nudge[1]))) ||
            o->display != q->display || o->math_length != q->math_length ||
            o->math_breaks != q->math_breaks || o->math_family_length != q->math_family_length ||
            (o->math_length + o->math_family_length &&
             memcmp(x.math_bytes + o->math_start, y.math_bytes + q->math_start,
                    o->math_length + o->math_family_length)))
        {
            return false;
        }
    }
    return true;
}

bool litryn_text_itemization_equal(const litryn_text_itemization *a,
                                   const litryn_text_itemization *b)
{
    litryn_text_itemization_view x;
    litryn_text_itemization_view y;
    if (!a || !b || litryn_text_itemization_get(a, &x) != LITRYN_OK ||
        litryn_text_itemization_get(b, &y) != LITRYN_OK || x.utf8_length != y.utf8_length ||
        x.paragraph_count != y.paragraph_count || x.item_count != y.item_count ||
        x.mapping_count != y.mapping_count || x.boundary_count != y.boundary_count ||
        x.object_count != y.object_count ||
        (x.utf8_length && memcmp(x.utf8, y.utf8, x.utf8_length)))
    {
        return false;
    }
    if (!litryn_text_objects_equal(&x, &y))
    {
        return false;
    }
    for (size_t i = 0; i < x.paragraph_count; ++i)
    {
        const litryn_text_paragraph *p = &x.paragraphs[i];
        const litryn_text_paragraph *q = &y.paragraphs[i];
        if (p->logical_start != q->logical_start || p->logical_length != q->logical_length ||
            p->first_item != q->first_item || p->item_count != q->item_count ||
            p->first_mapping != q->first_mapping || p->mapping_count != q->mapping_count ||
            p->kind != q->kind || p->context != q->context || p->object_place != q->object_place ||
            p->edge != q->edge || p->object_span != q->object_span ||
            p->unindented != q->unindented || p->lone_placement != q->lone_placement ||
            p->object_nudged != q->object_nudged || p->object_sized != q->object_sized ||
            !same_wrap(&p->object_wrap, &q->object_wrap) ||
            (p->object_nudged && (!same_length(p->object_nudge[0], q->object_nudge[0]) ||
                                  !same_length(p->object_nudge[1], q->object_nudge[1]))))
        {
            return false;
        }
    }
    size_t xa = 0;
    size_t ya = 0;
    for (size_t i = 0; i < x.item_count; ++i)
    {
        const litryn_text_item s = litryn_text_item_at(&x, &xa, i);
        const litryn_text_item t = litryn_text_item_at(&y, &ya, i);
        if (s.kind != t.kind || s.suppression != t.suppression ||
            s.logical_start != t.logical_start || s.logical_length != t.logical_length ||
            s.context != t.context || s.first_mapping != t.first_mapping ||
            s.mapping_count != t.mapping_count)
        {
            return false;
        }
    }
    xa = ya = 0;
    for (size_t i = 0; i < x.mapping_count; ++i)
    {
        const litryn_text_mapping s = litryn_text_mapping_at(&x, &xa, i);
        const litryn_text_mapping t = litryn_text_mapping_at(&y, &ya, i);
        if (!same_owner(s.owner, t.owner) || s.generated_start != t.generated_start ||
            s.generated_length != t.generated_length ||
            !litryn_authored_handle_equal(s.text, t.text) || s.fragment_index != t.fragment_index ||
            s.origin.source_entry != t.origin.source_entry || s.origin.start != t.origin.start ||
            s.origin.length != t.origin.length || s.origin.role != t.origin.role ||
            s.origin.occurrence != t.origin.occurrence || s.context != t.context ||
            s.logical_start != t.logical_start || s.logical_length != t.logical_length ||
            s.role != t.role)
        {
            return false;
        }
    }
    return true;
}

void litryn_text_chunk_hold(const litryn_text_chunk *c)
{
    if (c)
    {
        ++((litryn_text_chunk *)(void *)c)->references;
    }
}

void litryn_text_chunk_drop(const litryn_text_chunk *c)
{
    chunk_release((litryn_text_chunk *)(void *)c);
}
