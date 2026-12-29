#ifndef LITRYN_TOKEN_STORE_H
#define LITRYN_TOKEN_STORE_H
#include "blocks.h"
#include "litryn/change.h"
#include "litryn/lexer.h"

typedef struct litryn_incremental_stats
{
    size_t bytes, records, reused_records, reused_views, escalations;
    size_t change_entries, mapping_candidates, lexical_regions, lexical_merges;
    /* Bytes a syntax update parsed into an island it then gave up for a wider one: work beyond
     * `bytes` that a linear update keeps near zero. */
    size_t reparsed_bytes;
    bool full_fallback;
    litryn_blocks_work primary_publication, secondary_publication;
    litryn_blocks_work primary_cleanup, secondary_cleanup;
} litryn_incremental_stats;

typedef struct litryn_lexical_region
{
    size_t old_first, old_end, new_first, new_end;
    size_t old_start, old_length, new_start, new_length;
    size_t change_first, change_count;
} litryn_lexical_region;

/* Private, publication-specific lexical correspondence. The allocation owns an
 * exact transition copy followed by region_capacity normalized regions. */
typedef struct litryn_lexical_update
{
    litryn_allocator allocator;
    const struct litryn_token_stream *stream_identity; /* Compare only. */
    litryn_u64 old_publication, new_publication;
    litryn_text_transition transition;
    size_t region_count, region_capacity, allocation_size;
    litryn_text_change changes[];
} litryn_lexical_update;

static inline litryn_lexical_region *litryn_lexical_update_regions(litryn_lexical_update *update)
{
    return (litryn_lexical_region *)(update->changes + update->transition.count);
}

static inline const litryn_lexical_region *
litryn_lexical_update_regions_const(const litryn_lexical_update *update)
{
    return (const litryn_lexical_region *)(update->changes + update->transition.count);
}

struct litryn_token_stream
{
    litryn_allocator allocator;
    litryn_blocks tokens;
    size_t source_length;
    litryn_u64 source_revision;
    litryn_u64 publication;
    litryn_lexical_update *latest_update;
    size_t test_retain_failure; /* Test hook: the update's retain that fails (zero: none). */
    litryn_incremental_stats stats;
};

/* What the stream holds, moved to a stream of its own; the stream goes on with a copy that shares
 * every token's block, to be updated in place. litryn_token_stream_exchange puts it back: each
 * then holds what the other did. */
litryn_result litryn_token_stream_hold(litryn_token_stream *stream, litryn_token_stream **out);
void litryn_token_stream_exchange(litryn_token_stream *a, litryn_token_stream *b);

litryn_result litryn_tokens_init(litryn_blocks *store, litryn_allocator allocator);
litryn_token litryn_tokens_get(const litryn_blocks *store, size_t index);
litryn_result litryn_tokens_append(litryn_blocks *store, litryn_token token);
size_t litryn_tokens_restart(const litryn_blocks *s, size_t start);
bool litryn_token_neutral(litryn_token token);
void litryn_lexical_update_destroy(litryn_lexical_update *update);
litryn_result litryn_lexical_update_check(const litryn_lexical_update *update,
                                          const litryn_token_stream *stream,
                                          const litryn_blocks *old_tokens,
                                          const litryn_text_transition *transition);
/* Own an independent ledger, sharing only with its own old store. */
litryn_result litryn_tokens_ledger(litryn_blocks *out, const litryn_blocks *old,
                                   litryn_u64 old_token_publication, const litryn_token_stream *now,
                                   const litryn_text_transition *transition);
#endif
