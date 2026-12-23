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

static litryn_result reserve_more(litryn_vector *v, size_t count)
{
    return count > SIZE_MAX - v->length ? LITRYN_ERROR_OVERFLOW
                                        : litryn_vector_reserve(v, v->length + count);
}

litryn_result litryn_content_range_take(const litryn_content_range *range, bool *refused)
{
    const litryn_text_itemization_view *v = &range->last->records;
    const litryn_content_base from = range->from;
    const litryn_content_base to = range->to;
    const size_t at = range->end;
    litryn_text_itemization *r = range->items;
    litryn_typography_store *store = range->store;
    /* Where the chunks stand now: the last cut's. */
    const litryn_text_base now = litryn_text_build_next(&r->chunks);
    const litryn_content_shift m = {.occurrence = from.occurrence,
                                    .occurrences = now.occurrence - from.occurrence,
                                    .context = from.context,
                                    .contexts = store->contexts.length - from.context};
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
        TRY(litryn_typography_context_append(store, &x));
        litryn_typography_context_hold(&x);
    }
    /* Chunks, with their bytes, paragraphs and occurrences. */
    TRY(litryn_text_build_take(&r->chunks, r->chunk_allocator, v->chunks, range->first, at,
                               &range->source, range->restated, refused));
    if (*refused)
    {
        return LITRYN_OK;
    }
    r->item_count += to.item - from.item;
    r->mapping_count += to.mapping - from.mapping;
    r->chunk_logical += to.logical - from.logical;
    r->ended = at == v->chunk_count;
    return LITRYN_OK;
}
