#include "snapshot_chunks.h"
#include "section_units.h"
#include <stdint.h>
#include <string.h>

/* The bases of the records of the chunk at `p`, found when it was made: a story's origins all lie
 * in its source once shifted, so the least shifted is the least shifted by as much. */
static inline chunk_bases bases_of(const litryn_text_place *p, litryn_i64 shift)
{
    const litryn_evaluated_chunk_bases k = litryn_evaluated_chunk_bases_of(p);
    const litryn_u64 moved = k.source == UINT64_MAX ? UINT64_MAX : k.source + (litryn_u64)shift;
    const litryn_u64 source = moved < k.empty_source ? moved : k.empty_source;
    return (chunk_bases){
        source == UINT64_MAX ? 0 : source, k.occurrence == SIZE_MAX ? 0 : k.occurrence,
        k.construction == SIZE_MAX ? 0 : k.construction, k.context == SIZE_MAX ? 0 : k.context};
}

/* Whether the suppliers of the chunk at p, of x, and at q, of y, write the same values: what a
 * mapping of the one chunk both hold writes beyond its record is its supplier's, relative to the
 * bases, and an item's context is its first mapping's supplier's. */
static bool suppliers_equal(const litryn_evaluated_snapshot *x, const litryn_text_place *p,
                            const chunk_bases *xb, const litryn_evaluated_snapshot *y,
                            const litryn_text_place *q, const chunk_bases *yb)
{
    litryn_content_cursor xo = {0};
    litryn_content_cursor yo = {0};
    for (size_t k = 0; k < p->part->supplier_count; ++k)
    {
        const litryn_text_supplier s = litryn_text_place_supplier(p, k);
        const litryn_text_supplier t = litryn_text_place_supplier(q, k);
        const litryn_content_placement so =
            litryn_evaluated_placement_at(x, &xo, s.owner.occurrence);
        const litryn_content_placement to =
            litryn_evaluated_placement_at(y, &yo, t.owner.occurrence);
        if (s.owner.domain != t.owner.domain ||
            s.owner.occurrence - xb->occurrence != t.owner.occurrence - yb->occurrence ||
            so.component != to.component || so.reference_call != to.reference_call ||
            s.owner.construction - xb->construction != t.owner.construction - yb->construction ||
            s.context - xb->context != t.context - yb->context ||
            (positioned(s.owner.domain)
                 ? (litryn_u64)s.origin_base - xb->source != (litryn_u64)t.origin_base - yb->source
                 : s.origin_base != t.origin_base))
        {
            return false;
        }
    }
    return true;
}

/* Whether chunk_data writes the same bytes for the chunk at p, of x, and at q, of y: its values
 * compared, not written; with `held`, a chunk both views hold by what is theirs beside it alone.
 * Fresh views only (no shift). */
static bool chunk_equal(const litryn_evaluated_snapshot *x, const litryn_text_place *p,
                        const litryn_evaluated_snapshot *y, const litryn_text_place *q, bool held)
{
    const litryn_text_paragraph *xp = &p->part->paragraph;
    const litryn_text_paragraph *yp = &q->part->paragraph;
    const chunk_bases xb = bases_of(p, 0);
    const chunk_bases yb = bases_of(q, 0);
    if (!xp->record != !yp->record || xp->logical_start != yp->logical_start ||
        xp->logical_length != yp->logical_length || xp->first_item != yp->first_item ||
        xp->item_count != yp->item_count || xp->first_mapping != yp->first_mapping ||
        xp->mapping_count != yp->mapping_count)
    {
        return false;
    }
    if (held && p->chunk == q->chunk)
    {
        return suppliers_equal(x, p, &xb, y, q, &yb);
    }
    if (p->chunk->byte_count != q->chunk->byte_count ||
        p->chunk->item_count != q->chunk->item_count ||
        p->chunk->mapping_count != q->chunk->mapping_count ||
        /* An empty story's text has no storage, which memcmp may not be given. */
        (p->chunk->byte_count &&
         memcmp(p->chunk->bytes, q->chunk->bytes, p->chunk->byte_count) != 0))
    {
        return false;
    }
    litryn_text_cursor xi = {0};
    litryn_text_cursor yi = {0};
    for (size_t k = 0; k < p->chunk->item_count; ++k)
    {
        const litryn_text_item s = litryn_evaluated_item_at(x, &xi, p->item + k);
        const litryn_text_item t = litryn_evaluated_item_at(y, &yi, q->item + k);
        if (s.logical_start - p->logical != t.logical_start - q->logical ||
            s.logical_length != t.logical_length ||
            s.context - xb.context != t.context - yb.context || s.kind != t.kind)
        {
            return false;
        }
    }
    litryn_evaluated_mapping_cursor xm = {0};
    litryn_evaluated_mapping_cursor ym = {0};
    for (size_t k = 0; k < p->chunk->mapping_count; ++k)
    {
        const litryn_evaluated_mapping mx = litryn_evaluated_mapping_at(x, &xm, p->mapping + k);
        const litryn_evaluated_mapping my = litryn_evaluated_mapping_at(y, &ym, q->mapping + k);
        const litryn_evaluated_mapping *m = &mx;
        const litryn_evaluated_mapping *n = &my;
        if (m->source.logical_start - p->logical != n->source.logical_start - q->logical ||
            m->source.logical_length != n->source.logical_length ||
            m->placed.component != n->placed.component ||
            m->source.owner.domain != n->source.owner.domain ||
            m->source.owner.occurrence - xb.occurrence !=
                n->source.owner.occurrence - yb.occurrence ||
            m->placed.reference_call != n->placed.reference_call ||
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
    litryn_text_cursor xs = {0};
    litryn_text_cursor ys = {0};
    for (size_t i = 0; i < count;)
    {
        litryn_evaluated_seek(&cursor, i);
        const size_t end = cursor.end < count ? cursor.end : count;
        for (; i < end && cursor.was_first == SIZE_MAX; ++i)
        {
            out[i] = NULL;
            units->length = i + 1;
        }
        for (; i < end; ++i)
        {
            const size_t j = cursor.was_first + (i - cursor.first);
            const bool as_was = cursor.kept && !taken->moved;
            bool equal = as_was;
            if (!as_was || verify)
            {
                const litryn_text_place *now_at = litryn_text_place_at(&ys, y.records.chunks, i);
                const litryn_text_place *was_at = litryn_text_place_at(&xs, x.records.chunks, j);
                equal = equal || chunk_equal(&y, now_at, &x, was_at, true);
                if (verify && equal != chunk_equal(&y, now_at, &x, was_at, false))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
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
static bool unit_cut(const litryn_text_place *p, size_t held)
{
    if (held >= UNIT_PARAGRAPHS)
    {
        return true;
    }
    litryn_u64 h = 0xcbf29ce484222325u;
    const size_t read = p->chunk->byte_count > 16 ? 16 : p->chunk->byte_count;
    for (size_t i = 0; i < read; ++i)
    {
        h = (h ^ p->chunk->bytes[i]) * 0x100000001b3u;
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
                                 litryn_text_cursor *chunks, litryn_i64 shift, outline_chunk *out)
{
    binding_span span = {0};
    for (size_t i = first;; ++i)
    {
        const litryn_text_place *p = litryn_text_place_at(chunks, v->records.chunks, i);
        if (out || i == first)
        {
            const chunk_bases bases = bases_of(p, shift);
            if (out)
            {
                out[i] = (outline_chunk){{p->logical, p->item, p->mapping}, bases, 0};
            }
            if (i == first)
            {
                span.context = bases.context;
            }
        }
        if (i == v->paragraph_count || unit_cut(p, i + 1 - first))
        {
            span.limit = i + 1;
            return span;
        }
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
    litryn_text_cursor chunks = {0};
    for (size_t i = 0; r == LITRYN_OK && i <= v->paragraph_count;)
    {
        const binding_span span = o ? (binding_span){o[i].limit, o[i].bases.context}
                                    : binding_unit(v, i, &chunks, 0, NULL);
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
    litryn_text_cursor chunks = {0};
    for (size_t first = 0; first < count;)
    {
        const size_t next = binding_unit(v, first, &chunks, shift, o).limit;
        o[first].limit = next;
        first = next;
    }
    o[count] = (outline_chunk){.at = {v->text_length, v->item_count, v->mapping_count}};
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
