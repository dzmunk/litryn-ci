#include "snapshot_chunks.h"
#include "section_units.h"
#include <stdint.h>
#include <string.h>

/* The bases of the records [first_item, item_end) and [first_mapping, mapping_end): chunk c's,
 * found when the view built it, when they are exactly its records (a story's origins all lie in
 * its source once shifted, so the least shifted is the least shifted by as much). */
chunk_bases litryn_snapshot_bases(const litryn_evaluated_snapshot *v, size_t c, size_t first_item,
                                  size_t item_end, size_t first_mapping, size_t mapping_end,
                                  litryn_i64 shift)
{
    chunk_bases b = {UINT64_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    const litryn_text_chunk_place *places = v->records.chunks;
    const size_t n = v->records.chunk_count;
    /* A view's places partition its records in order (evaluated_view checks it), so a chunk's
     * records end where the next one's begin, or with the view's: its chunk is not read. */
    if (c < n && places[c].item == first_item && places[c].mapping == first_mapping &&
        (c + 1 < n ? places[c + 1].item : v->item_count) == item_end &&
        (c + 1 < n ? places[c + 1].mapping : v->mapping_count) == mapping_end)
    {
        const litryn_evaluated_chunk_bases *k = &v->bases[c];
        const litryn_u64 moved =
            k->source == UINT64_MAX ? UINT64_MAX : k->source + (litryn_u64)shift;
        b = (chunk_bases){moved < k->empty_source ? moved : k->empty_source, k->occurrence,
                          k->construction, k->context};
    }
    else
    {
        size_t at = 0;
        for (size_t i = first_item; i < item_end; ++i)
        {
            const size_t context = litryn_evaluated_item_at(v, &at, i).context;
            b.context = context < b.context ? context : b.context;
        }
        at = 0;
        for (size_t i = first_mapping; i < mapping_end; ++i)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(&v->records, &at, i);
            const litryn_u64 start =
                (litryn_u64)m.origin.start + (litryn_u64)(m.origin.length ? shift : 0);
            b.source = start < b.source && !m.origin.source_entry && positioned(m.owner.domain)
                           ? start
                           : b.source;
            b.occurrence = m.owner.occurrence < b.occurrence ? m.owner.occurrence : b.occurrence;
            b.construction =
                m.owner.construction < b.construction ? m.owner.construction : b.construction;
            b.context = m.context < b.context ? m.context : b.context;
        }
    }
    return (chunk_bases){
        b.source == UINT64_MAX ? 0 : b.source, b.occurrence == SIZE_MAX ? 0 : b.occurrence,
        b.construction == SIZE_MAX ? 0 : b.construction, b.context == SIZE_MAX ? 0 : b.context};
}

/* Whether chunk_data writes the same bytes for chunk i of x and chunk j of y: its values compared,
 * not written. Fresh views only (no shift). */
static bool chunk_equal(const litryn_evaluated_snapshot *x, const chunk_range *xs, size_t i,
                        const litryn_evaluated_snapshot *y, const chunk_range *ys, size_t j,
                        bool held)
{
    const chunk_range xa = xs[0];
    const chunk_range xe = xs[1];
    const chunk_range ya = ys[0];
    const chunk_range ye = ys[1];
    const litryn_text_paragraph *xp = i < x->paragraph_count ? &x->paragraphs[i] : NULL;
    const litryn_text_paragraph *yp = j < y->paragraph_count ? &y->paragraphs[j] : NULL;
    /* Both views hold the same chunk as these records: the text is its own, the same bytes. */
    const bool both = held && i < x->records.chunk_count && j < y->records.chunk_count &&
                      x->records.chunks[i].chunk == y->records.chunks[j].chunk &&
                      x->records.chunks[i].logical == xa.text &&
                      y->records.chunks[j].logical == ya.text;
    if (!xp != !yp || xe.text - xa.text != ye.text - ya.text ||
        xe.item - xa.item != ye.item - ya.item ||
        xe.mapping - xa.mapping != ye.mapping - ya.mapping ||
        /* An empty story's text has no storage, which memcmp may not be given. */
        (!both && xe.text > xa.text &&
         memcmp(x->text + xa.text, y->text + ya.text, xe.text - xa.text)))
    {
        return false;
    }
    if (xp &&
        (xp->logical_start - xa.text != yp->logical_start - ya.text ||
         xp->logical_length != yp->logical_length ||
         xp->first_item - xa.item != yp->first_item - ya.item || xp->item_count != yp->item_count ||
         xp->first_mapping - xa.mapping != yp->first_mapping - ya.mapping ||
         xp->mapping_count != yp->mapping_count))
    {
        return false;
    }
    const chunk_bases xb = litryn_snapshot_bases(x, i, xa.item, xe.item, xa.mapping, xe.mapping, 0);
    const chunk_bases yb = litryn_snapshot_bases(y, j, ya.item, ye.item, ya.mapping, ye.mapping, 0);
    if (held && i < x->records.chunk_count && j < y->records.chunk_count &&
        x->records.chunks[i].chunk == y->records.chunks[j].chunk &&
        x->records.chunks[i].item == xa.item && y->records.chunks[j].item == ya.item &&
        x->records.chunks[i].mapping == xa.mapping && y->records.chunks[j].mapping == ya.mapping &&
        x->records.chunks[i].chunk->item_count == xe.item - xa.item &&
        x->records.chunks[i].chunk->mapping_count == xe.mapping - xa.mapping)
    {
        /* The same chunk, held by both views: the same records. What a mapping writes beyond its
         * record is its supplier's, relative to the bases; an item's context is its first
         * mapping's supplier's. */
        const litryn_text_chunk *c = x->records.chunks[i].chunk;
        const litryn_text_supplier *ss = x->records.suppliers + x->records.chunks[i].supplier;
        const litryn_text_supplier *ts = y->records.suppliers + y->records.chunks[j].supplier;
        for (size_t k = 0; k < c->supplier_count; ++k)
        {
            const litryn_text_supplier *s = &ss[k];
            const litryn_text_supplier *t = &ts[k];
            const litryn_evaluated_occurrence *so = &x->occurrences[s->owner.occurrence];
            const litryn_evaluated_occurrence *to = &y->occurrences[t->owner.occurrence];
            if (s->owner.domain != t->owner.domain ||
                s->owner.occurrence - xb.occurrence != t->owner.occurrence - yb.occurrence ||
                so->component != to->component ||
                so->source.reference_call != to->source.reference_call ||
                s->owner.construction - xb.construction !=
                    t->owner.construction - yb.construction ||
                s->context - xb.context != t->context - yb.context ||
                (positioned(s->owner.domain) ? (litryn_u64)s->origin_base - xb.source !=
                                                   (litryn_u64)t->origin_base - yb.source
                                             : s->origin_base != t->origin_base))
            {
                return false;
            }
        }
        return true;
    }
    size_t xi = 0;
    size_t yi = 0;
    for (size_t k = 0; k < xe.item - xa.item; ++k)
    {
        const litryn_text_item s = litryn_evaluated_item_at(x, &xi, xa.item + k);
        const litryn_text_item t = litryn_evaluated_item_at(y, &yi, ya.item + k);
        if (s.logical_start - xa.text != t.logical_start - ya.text ||
            s.logical_length != t.logical_length ||
            s.context - xb.context != t.context - yb.context || s.kind != t.kind)
        {
            return false;
        }
    }
    for (size_t k = 0; k < xe.mapping - xa.mapping; ++k)
    {
        const litryn_evaluated_mapping mx = litryn_evaluated_mapping_at(x, &xi, xa.mapping + k);
        const litryn_evaluated_mapping my = litryn_evaluated_mapping_at(y, &yi, ya.mapping + k);
        const litryn_evaluated_mapping *m = &mx;
        const litryn_evaluated_mapping *n = &my;
        if (m->source.logical_start - xa.text != n->source.logical_start - ya.text ||
            m->source.logical_length != n->source.logical_length || m->component != n->component ||
            m->source.owner.domain != n->source.owner.domain ||
            m->source.owner.occurrence - xb.occurrence !=
                n->source.owner.occurrence - yb.occurrence ||
            x->occurrences[m->source.owner.occurrence].source.reference_call !=
                y->occurrences[n->source.owner.occurrence].source.reference_call ||
            m->source.owner.construction - xb.construction !=
                n->source.owner.construction - yb.construction ||
            m->source.context - xb.context != n->source.context - yb.context ||
            (positioned(m->source.owner.domain)
                 ? (litryn_u64)m->source.origin.start - xb.source !=
                       (litryn_u64)n->source.origin.start - yb.source
                 : m->source.origin.start != n->source.origin.start) ||
            m->source.origin.length != n->source.origin.length ||
            m->source.generated_start != n->source.generated_start ||
            m->source.generated_length != n->source.generated_length)
        {
            return false;
        }
    }
    return true;
}

/* The next chunk's half-open bounds are the last end and the
 * paragraph's ends. Each cursor advances once, including across a
 * replacement or the trailing chunk with no paragraph. */
static void next_bounds(const litryn_evaluated_snapshot *v, size_t i, chunk_range bounds[2])
{
    bounds[0] = bounds[1];
    bounds[1] = chunk_end(v, i < v->paragraph_count ? &v->paragraphs[i] : NULL, bounds[0]);
}

litryn_result litryn_snapshot_chunks_take(const litryn_evaluated_view *last,
                                          const litryn_evaluated_view *now,
                                          const litryn_evaluated_taken *taken, bool verify,
                                          const litryn_vector *previous, litryn_vector *units)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (litryn_evaluated_get(last, &x) != LITRYN_OK || litryn_evaluated_get(now, &y) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_evaluated_ranges_fit(taken, x.paragraph_count, y.paragraph_count))
    {
        return LITRYN_OK;
    }
    if (y.paragraph_count == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t count = y.paragraph_count + 1;
    const litryn_result result = litryn_vector_reserve_exact(units, count);
    if (result != LITRYN_OK)
    {
        return result;
    }
    const size_t available = previous ? previous->length : 0;
    litryn_section_unit *const *old = available ? previous->data : NULL;
    litryn_section_unit **out = units->data;
    litryn_evaluated_cursor cursor = {.taken = taken};
    chunk_range xs[2] = {{0}};
    chunk_range ys[2] = {{0}};
    size_t before = 0;
    for (size_t i = 0; i < count;)
    {
        litryn_evaluated_seek(&cursor, i);
        const size_t end = cursor.end < count ? cursor.end : count;
        if (cursor.was_first == SIZE_MAX)
        {
            for (; i < end; ++i)
            {
                next_bounds(&y, i, ys);
                out[i] = NULL;
            }
            units->length = end;
            continue;
        }
        /* The shared cursor pairs intervals. Advance the old paragraph
         * boundaries over skipped or deleted records only when needed. */
        const size_t first = cursor.was_first + (i - cursor.first);
        while (before < first)
        {
            next_bounds(&x, before++, xs);
        }
        for (; i < end; ++i)
        {
            const size_t j = before++;
            next_bounds(&y, i, ys);
            next_bounds(&x, j, xs);
            const bool equal =
                (cursor.kept && !taken->moved) || chunk_equal(&y, ys, i, &x, xs, j, true);
            if (verify && equal != chunk_equal(&y, ys, i, &x, xs, j, false))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_section_unit *u = equal && j < available ? old[j] : NULL;
            if (u)
            {
                litryn_section_unit_hold(u);
            }
            out[i] = u;
            units->length = i + 1;
        }
    }
    if (!available)
    {
        /* Verification without a shareable previous write held no units. */
        units->length = 0;
    }
    return LITRYN_OK;
}

/* A cut after the paragraph depends on its first 16 bytes or the unit
 * reaching its paragraph limit. The final chunk always closes the unit. */
static bool unit_cut(const litryn_evaluated_snapshot *v, size_t text_start, size_t text_end,
                     size_t held)
{
    if (held >= UNIT_PARAGRAPHS)
    {
        return true;
    }
    litryn_u64 h = 0xcbf29ce484222325u;
    const size_t end = text_end - text_start > 16 ? text_start + 16 : text_end;
    for (size_t i = text_start; i < end; ++i)
    {
        h = (h ^ v->text[i]) * 0x100000001b3u;
    }
    return (h >> 59 & 31) == 31;
}

typedef struct
{
    size_t limit;
    size_t context;
} binding_span;

/* Walk one bindings unit. The writer needs each chunk's bases, but the
 * comparison of context units reads only the first. Both use the same cuts. */
static binding_span binding_unit(const litryn_evaluated_snapshot *v, size_t first,
                                 chunk_range *cursor, litryn_i64 shift, outline_chunk *out)
{
    binding_span span = {0};
    chunk_range at = *cursor;
    for (size_t i = first;; ++i)
    {
        const litryn_text_paragraph *p = i < v->paragraph_count ? &v->paragraphs[i] : NULL;
        const chunk_range end = chunk_end(v, p, at);
        if (out || i == first)
        {
            const chunk_bases bases =
                litryn_snapshot_bases(v, i, at.item, end.item, at.mapping, end.mapping, shift);
            if (out)
            {
                out[i] = (outline_chunk){at, bases, 0};
            }
            if (i == first)
            {
                span.context = bases.context;
            }
        }
        if (!p || unit_cut(v, at.text, end.text, i + 1 - first))
        {
            *cursor = end;
            span.limit = i + 1;
            return span;
        }
        at = end;
    }
}

litryn_result litryn_snapshot_context_starts(const litryn_evaluated_snapshot *v,
                                             const outline_chunk *o, litryn_vector *firsts)
{
    firsts->length = 0;
    if (!v->context_count)
    {
        return LITRYN_OK;
    }
    const size_t zero = 0;
    litryn_result r = litryn_vector_append(firsts, &zero, 1);
    size_t cut = 0;
    chunk_range cursor = {0};
    for (size_t i = 0; r == LITRYN_OK && i <= v->paragraph_count;)
    {
        const binding_span span = o ? (binding_span){o[i].limit, o[i].bases.context}
                                    : binding_unit(v, i, &cursor, 0, NULL);
        const size_t context = span.context;
        i = span.limit;
        if (cut < context)
        {
            cut = context;
            if (context < v->context_count)
            {
                r = litryn_vector_append(firsts, &context, 1);
            }
        }
    }
    return r;
}

/* v's chunks, paragraph_count + 1 of them, then their end (*out, paragraph_count + 2 entries, the
 * caller's to free with litryn_snapshot_outline_free). Bases are shifted by shift (a retained
 * story's). */
litryn_result litryn_snapshot_outline_make(litryn_allocator a, const litryn_evaluated_snapshot *v,
                                           litryn_i64 shift, outline_chunk **out)
{
    const size_t count = v->paragraph_count + 1;
    if (count > SIZE_MAX / sizeof(outline_chunk) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    outline_chunk *o = NULL;
    const litryn_result r =
        litryn_allocate(a, (count + 1) * sizeof(*o), _Alignof(outline_chunk), (void **)&o);
    if (r != LITRYN_OK)
    {
        return r;
    }
    chunk_range at = {0};
    for (size_t first = 0; first < count;)
    {
        const size_t next = binding_unit(v, first, &at, shift, o).limit;
        o[first].limit = next;
        first = next;
    }
    o[count] = (outline_chunk){.at = at};
    *out = o;
    return LITRYN_OK;
}

void litryn_snapshot_outline_free(litryn_allocator a, const litryn_evaluated_snapshot *v,
                                  outline_chunk *o)
{
    if (o)
    {
        litryn_deallocate(a, o, (v->paragraph_count + 2) * sizeof(*o), _Alignof(outline_chunk));
    }
}

size_t litryn_snapshot_target_position(litryn_snapshot_target_cursor *cursor,
                                       const litryn_vector *runs, const litryn_vector *firsts,
                                       size_t first, size_t end)
{
    const litryn_forward_run *r = runs->data;
    while (cursor->run < runs->length && first >= r[cursor->run].first + r[cursor->run].count)
    {
        ++cursor->run;
    }
    if (cursor->run == runs->length)
    {
        return SIZE_MAX;
    }
    r += cursor->run;
    if (first < r->first || end > r->first + r->count)
    {
        return SIZE_MAX;
    }
    const size_t was = r->previous + (first - r->first);
    const size_t *at = firsts->data;
    while (cursor->unit < firsts->length && at[cursor->unit] < was)
    {
        ++cursor->unit;
    }
    return cursor->unit < firsts->length && at[cursor->unit] == was ? cursor->unit : SIZE_MAX;
}

/* Mapping targets follow the capture's chunk order. Paragraph targets
 * follow them in paragraph order, then any forwarded gaps. Both ordered
 * ranges use the binding cuts. Empty paragraphs can share a text offset
 * without sharing a chunk. No target is renumbered by a cut. */
size_t litryn_snapshot_target_end(const litryn_forward_targets *t, const outline_chunk *o,
                                  size_t paragraphs, size_t first, size_t *paragraph)
{
    if (first < t->held_targets)
    {
        while (t->chunked && *paragraph <= paragraphs)
        {
            *paragraph = o[*paragraph].limit;
            const size_t end = litryn_forward_chunk_first(t, *paragraph);
            if (end > first)
            {
                return end;
            }
        }
        return t->held_targets;
    }
    if (first == t->held_targets)
    {
        *paragraph = 0;
    }
    if (first - t->held_targets < t->blank_targets)
    {
        while (*paragraph < paragraphs)
        {
            *paragraph = o[*paragraph].limit;
            const size_t end = litryn_forward_paragraph_first(t, *paragraph);
            if (end > first)
            {
                return end;
            }
        }
    }
    return litryn_forward_target_count(t);
}
