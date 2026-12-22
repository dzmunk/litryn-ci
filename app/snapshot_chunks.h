#ifndef LITRYN_SNAPSHOT_CHUNKS_H
#define LITRYN_SNAPSHOT_CHUNKS_H
#include "evaluated_view.h"

/* Whether an owner's origins are source positions: authored text's and source trivia's. A
 * generated origin is none (semantic_flow.h): a unit writes it as it is, never relative to its
 * chunk's source base, which it takes no part in. */
static inline bool positioned(litryn_flow_domain domain)
{
    return domain == LITRYN_FLOW_AUTHORED || domain == LITRYN_FLOW_SOURCE_TRIVIA;
}

typedef struct chunk_bases
{
    litryn_u64 source;
    size_t occurrence, construction, context;
} chunk_bases;

typedef struct chunk_range
{
    size_t text, item, mapping;
} chunk_range;

static inline chunk_range chunk_end(const litryn_evaluated_snapshot *v,
                                    const litryn_text_paragraph *p, chunk_range at)
{
    chunk_range end = at;
    if (p)
    {
        end.text = p->logical_start + p->logical_length;
        end.item = p->first_item + p->item_count;
        end.mapping = p->first_mapping + p->mapping_count;
    }
    else
    {
        end = (chunk_range){v->text_length, v->item_count, v->mapping_count};
    }
    end.text = end.text < at.text ? at.text : end.text;
    end.item = end.item < at.item ? at.item : end.item;
    end.mapping = end.mapping < at.mapping ? at.mapping : end.mapping;
    return end;
}

chunk_bases litryn_snapshot_bases(const litryn_evaluated_snapshot *v, size_t c, size_t first_item,
                                  size_t item_end, size_t first_mapping, size_t mapping_end,
                                  litryn_i64 shift);

/* For every paragraph and the trailing chunk, the corresponding prior
 * snapshot unit, or SIZE_MAX when it must be written. Empty without a
 * trusted view transition. The caller owns count entries allocated with a. */
typedef struct litryn_snapshot_chunks
{
    size_t *match;
    size_t count, changed;
} litryn_snapshot_chunks;

litryn_result litryn_snapshot_chunks_build(litryn_allocator a, const litryn_evaluated_view *last,
                                           const litryn_evaluated_view *now,
                                           const litryn_evaluated_taken *taken,
                                           const litryn_evaluated_run *runs, size_t run_count,
                                           bool verify, litryn_snapshot_chunks *out);
#endif
