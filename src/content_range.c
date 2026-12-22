#include "content_range.h"
#include "text_flow.h"
#include "typography_build.h"

#define TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

litryn_result litryn_content_source_map(litryn_edit_map *map, const litryn_content_splice *splices,
                                        size_t count)
{
    litryn_edit_map_clear(map);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_content_splice *s = &splices[i];
        TRY(litryn_edit_map_state(map, LITRYN_EDIT_SOURCE, s->start, s->end, s->length));
    }
    return LITRYN_OK;
}

static size_t moved_occurrence(const litryn_content_shift *m, size_t o)
{
    return o != SIZE_MAX && o >= m->occurrence ? o + m->occurrences : o; /* Modular. */
}

static size_t moved_context(const litryn_content_shift *m, size_t c)
{
    return c != LITRYN_TYPOGRAPHY_NONE && c >= m->context ? c + m->contexts : c; /* Modular. */
}

/* A paragraph block naming a context a taken run's contexts move: not moved with it. */
static bool names_context(const litryn_content_shift *m, const litryn_publishing_paragraph *p)
{
    return m->contexts && p &&
           ((p->drop_cap_context && p->drop_cap_context >= m->context) ||
            (p->first_line_context && p->first_line_context >= m->context));
}

/* The inline objects of `v` from logical byte `from` to `to`, appended to `r`'s, each moved by
 * `logical` (modular) and its notation and artwork name copied: an object's record is its
 * chunk's. */
static litryn_result take_objects(litryn_text_itemization *r, const litryn_text_itemization_view *v,
                                  size_t from, size_t to, size_t logical)
{
    for (size_t i = litryn_text_object_from(v, from);
         i < v->object_count && v->objects[i].logical_start < to; ++i)
    {
        litryn_text_object x = v->objects[i];
        x.logical_start += logical;
        TRY(litryn_held_names_copy(&r->names, x.artwork ? x.resource : NULL, &x.resource));
        if (x.math)
        {
            const size_t start = r->math_bytes.length;
            TRY(litryn_vector_append(&r->math_bytes, v->math_bytes + x.math_start,
                                     x.math_length + x.math_family_length));
            x.math_start = start;
        }
        TRY(litryn_vector_push(&r->objects, &x, sizeof(x)));
    }
    return LITRYN_OK;
}

static litryn_result reserve_more(litryn_vector *v, size_t count)
{
    return count > SIZE_MAX - v->length ? LITRYN_ERROR_OVERFLOW
                                        : litryn_vector_reserve(v, v->length + count);
}

static bool move_supplier(const litryn_edit_index *source, litryn_text_supplier *s, bool mapped)
{
    return !mapped || !litryn_text_supplier_positioned(s) ||
           litryn_edit_index_side(source, s->origin_base, &s->origin_base) != LITRYN_EDIT_INSIDE;
}

litryn_result litryn_content_take_places(litryn_text_itemization *r,
                                         const litryn_text_itemization_view *v, size_t first,
                                         size_t end, const litryn_content_shift *m,
                                         const litryn_edit_index *source, bool *refused)
{
    if (first > end || end > v->chunk_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (first == end)
    {
        return LITRYN_OK;
    }
    const size_t start = v->chunks[first].supplier;
    const size_t limit = end < v->chunk_count ? v->chunks[end].supplier : v->supplier_count;
    if (start > limit || limit > v->supplier_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(reserve_more(&r->chunks, end - first));
    const size_t base = r->suppliers.length;
    if (limit > start)
    {
        TRY(litryn_vector_append(&r->suppliers, v->suppliers + start, limit - start));
    }
    litryn_text_chunk_place *out = r->chunks.data;
    litryn_text_supplier *suppliers = r->suppliers.data;
    size_t cursor = start;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_text_chunk_place *was = &v->chunks[i];
        const litryn_text_chunk *k = was->chunk;
        if (was->supplier != cursor || k->supplier_count > limit - cursor)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (k->supplier_count && !k->reaches)
        {
            *refused = true;
            return LITRYN_OK;
        }
        const size_t at = base + (cursor - start);
        for (size_t s = 0; s < k->supplier_count; ++s)
        {
            litryn_text_supplier *x = &suppliers[at + s];
            if (!move_supplier(source, x, k->reaches[s].mapped))
            {
                *refused = true;
                return LITRYN_OK;
            }
            x->owner.occurrence = moved_occurrence(m, x->owner.occurrence);
            x->context = moved_context(m, x->context);
        }
        cursor += k->supplier_count;
        if (k->bytes_held > SIZE_MAX - r->chunk_bytes)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        out[r->chunks.length++] = (litryn_text_chunk_place){.chunk = k,
                                                            .logical = was->logical + m->logical,
                                                            .item = was->item + m->items,
                                                            .mapping = was->mapping + m->mappings,
                                                            .supplier = at};
        litryn_text_chunk_hold(k);
        r->chunk_bytes += k->bytes_held;
    }
    return cursor == limit ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_content_range_take(const litryn_content_range *range, bool *refused)
{
    const litryn_text_itemization_view *v = &range->last->records;
    const litryn_content_base from = range->from;
    const litryn_content_base to = range->to;
    const size_t at = range->end;
    litryn_text_itemization *r = range->items;
    litryn_typography_store *store = range->store;
    litryn_vector *occurrences = range->occurrences;
    const litryn_content_shift m = {.occurrence = from.occurrence,
                                    .occurrences = occurrences->length - from.occurrence,
                                    .context = from.context,
                                    .contexts = store->contexts.length - from.context,
                                    .edges = range->first ? range->child - from.edge : 0,
                                    .logical = r->bytes.length - from.logical,
                                    .items = r->item_count - from.item,
                                    .mappings = r->mapping_count - from.mapping};
    /* Contexts. */
    size_t count = 0;
    const litryn_typography_context *cs =
        litryn_typography_store_contexts(range->last->store, &count);
    TRY(reserve_more(&store->contexts, to.context - from.context));
    for (size_t c = from.context; c < to.context; ++c)
    {
        litryn_typography_context x = cs[c];
        if (x.note || names_context(&m, x.paragraph_defaults))
        {
            *refused = true;
            return LITRYN_OK;
        }
        x.parent = moved_context(&m, x.parent);
        x.paragraph_scope = moved_context(&m, x.paragraph_scope);
        x.first_line = x.first_line ? 1 + moved_context(&m, x.first_line - 1) : 0;
        x.identity.occurrence = moved_occurrence(&m, x.identity.occurrence);
        TRY(litryn_vector_push(&store->contexts, &x, sizeof(x)));
        litryn_typography_context_hold(&x);
    }
    /* Occurrences, and their chunks' nodes, which no walk reads. */
    TRY(reserve_more(occurrences, to.occurrence - from.occurrence));
    TRY(reserve_more(range->identities, to.occurrence - from.occurrence));
    static const litryn_u64 no_node = 0;
    for (size_t o = from.occurrence; o < to.occurrence; ++o)
    {
        litryn_content_occurrence x = *litryn_content_previous_occurrence(range->last, o);
        if (x.note_mark)
        {
            *refused = true;
            return LITRYN_OK;
        }
        x.owner.occurrence = moved_occurrence(&m, x.owner.occurrence);
        x.edge = x.parent == 0 ? x.edge + m.edges : x.edge; /* Modular. */
        x.parent = moved_occurrence(&m, x.parent);
        x.context = moved_context(&m, x.context);
        TRY(litryn_vector_push(occurrences, &x, sizeof(x)));
        TRY(litryn_vector_push(range->identities, &no_node, sizeof(no_node)));
    }
    /* Bytes, paragraphs, boundaries, suppliers and chunks. */
    if (to.logical > from.logical)
    {
        TRY(litryn_vector_append(&r->bytes, v->utf8 + from.logical, to.logical - from.logical));
    }
    TRY(take_objects(r, v, from.logical, to.logical, m.logical));
    const size_t paragraphs = at < v->paragraph_count ? at : v->paragraph_count;
    if (paragraphs > range->first)
    {
        TRY(reserve_more(&r->paragraphs, paragraphs - range->first));
    }
    for (size_t i = range->first; i < paragraphs; ++i)
    {
        litryn_text_paragraph x = v->paragraphs[i];
        if (names_context(&m, x.paragraph_defaults) ||
            !litryn_content_move_marker(&range->source, &x))
        {
            *refused = true;
            return LITRYN_OK;
        }
        x.identity.occurrence = moved_occurrence(&m, x.identity.occurrence);
        x.context = moved_context(&m, x.context);
        x.object_resource = x.object ? "" : x.object_resource; /* As assemble's. */
        x.logical_start += m.logical;
        x.first_item += m.items;
        x.first_mapping += m.mappings;
        TRY(litryn_vector_push(&r->paragraphs, &x, sizeof(x)));
        /* Held as a paragraph the flow makes holds its block, released as that one is. */
        litryn_typography_paragraph_hold(x.paragraph_defaults);
    }
    TRY(reserve_more(&r->boundaries, to.boundary - from.boundary));
    for (size_t i = from.boundary; i < to.boundary; ++i)
    {
        litryn_text_boundary x = v->boundaries[i];
        if (!litryn_content_move_boundary(&range->source, &x))
        {
            *refused = true;
            return LITRYN_OK;
        }
        x.owner.occurrence = moved_occurrence(&m, x.owner.occurrence);
        x.logical_offset += m.logical;
        TRY(litryn_vector_push(&r->boundaries, &x, sizeof(x)));
    }
    TRY(litryn_content_take_places(r, v, range->first, at, &m, &range->source, refused));
    if (*refused)
    {
        return LITRYN_OK;
    }
    r->item_count += to.item - from.item;
    r->mapping_count += to.mapping - from.mapping;
    r->chunk_logical = r->bytes.length;
    return LITRYN_OK;
}
