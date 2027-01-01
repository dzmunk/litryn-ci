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

litryn_result litryn_content_range_take(const litryn_content_range *range, bool *refused)
{
    const litryn_text_itemization_view *v = &range->last->records;
    const litryn_content_base from = range->from;
    const litryn_content_base to = range->to;
    const size_t at = range->end;
    litryn_text_itemization *r = range->items;
    const litryn_typography_cut first = {.context = from.context, .occurrence = from.occurrence};
    const litryn_typography_cut end = {.context = to.context, .occurrence = to.occurrence};
    TRY(litryn_typography_store_share(range->store, range->last->store, first, end, range->restated,
                                      refused));
    if (*refused)
    {
        return LITRYN_OK;
    }
    /* Chunks, with their bytes, paragraphs and occurrences. */
    TRY(litryn_text_build_take(&r->chunks, r->chunk_allocator, v->chunks, range->first, at,
                               &range->source, range->restated, range->edges, refused));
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
