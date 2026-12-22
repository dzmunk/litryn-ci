#ifndef LITRYN_SNAPSHOT_CHUNKS_H
#define LITRYN_SNAPSHOT_CHUNKS_H
#include "evaluated_view.h"
#include "forward_targets.h"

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

/* Hold previous units at matching chunks in the initialized empty
 * vector, leaving NULL where bytes must be written. The caller drops
 * all appended references even on verification failure. A NULL
 * previous checks the transition without retaining any units. */
litryn_result litryn_snapshot_chunks_take(const litryn_evaluated_view *last,
                                          const litryn_evaluated_view *now,
                                          const litryn_evaluated_taken *taken, bool verify,
                                          const litryn_vector *previous, litryn_vector *units);

/* One outline supplies the bindings, context and target units. Only the
 * first chunk of a unit names the first chunk past it in limit. */
#define UNIT_PARAGRAPHS 128u

typedef struct outline_chunk
{
    chunk_range at;
    chunk_bases bases;
    size_t limit;
} outline_chunk;

/* The first context of each unit. Read an existing outline or pass NULL to visit
 * only the bindings needed by the first chunk of each unit. */
litryn_result litryn_snapshot_context_starts(const litryn_evaluated_snapshot *,
                                             const outline_chunk *, litryn_vector *firsts);
litryn_result litryn_snapshot_outline_make(litryn_allocator a, const litryn_evaluated_snapshot *v,
                                           litryn_i64 shift, outline_chunk **out);
void litryn_snapshot_outline_free(litryn_allocator a, const litryn_evaluated_snapshot *v,
                                  outline_chunk *o);

/* The unit in the preceding write covering this same retained range,
 * or SIZE_MAX. Both cursors advance in order, starting at zero. */
typedef struct litryn_snapshot_target_cursor
{
    size_t run, unit;    /* Retained range and matching unit in the preceding write. */
    size_t hint;         /* Chunk holding the latest target visited. */
    size_t index, count; /* Unit in this write and total for an end-relative match. */
} litryn_snapshot_target_cursor;

size_t litryn_snapshot_target_position(litryn_snapshot_target_cursor *, const litryn_vector *runs,
                                       const litryn_vector *firsts, size_t first, size_t end);

/* With *paragraph initially zero, return consecutive nonempty ranges in
 * target order. first is a target index below litryn_forward_target_count. */
size_t litryn_snapshot_target_end(const litryn_forward_targets *t, const outline_chunk *o,
                                  size_t paragraphs, size_t first, size_t *paragraph);
#endif
