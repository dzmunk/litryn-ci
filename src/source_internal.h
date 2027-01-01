#ifndef LITRYN_SOURCE_INTERNAL_H
#define LITRYN_SOURCE_INTERNAL_H

/* Private implementation/test surface. Node indexes, pool layout, and tuning
 * constants are not public identities or ABI. */
#include "litryn/vector.h"
#include "source_cursor.h"
#include "source_metrics.h"
#include "source_text.h"

#ifndef LITRYN_ENABLE_SOURCE_METRICS
#define LITRYN_ENABLE_SOURCE_METRICS 0
#endif

#define LITRYN_SOURCE_LEAF_CAPACITY 32u
#define LITRYN_SOURCE_INTERNAL_CAPACITY 32u
#define LITRYN_SOURCE_NODE_SLAB_CAPACITY 32u
#define LITRYN_SOURCE_NODE_NONE SIZE_MAX

typedef struct litryn_source_piece
{
    size_t offset;
    size_t length;
    bool added;
} litryn_source_piece;

typedef struct litryn_source_child
{
    litryn_source_node_id node;
    size_t width;
    size_t pieces;
} litryn_source_child;

typedef enum litryn_source_node_kind
{
    LITRYN_SOURCE_NODE_FREE = 0,
    LITRYN_SOURCE_NODE_LEAF = 1,
    LITRYN_SOURCE_NODE_INTERNAL = 2
} litryn_source_node_kind;

/* Two spare records permit local insertion/splitting to be staged in-place.
 * Published nodes never exceed the publicized private capacities above. */
typedef struct litryn_source_node
{
    size_t references;
    size_t next_free;
    size_t width;
    size_t pieces;
    size_t count;
    litryn_source_node_kind kind;

    union
    {
        litryn_source_piece leaf[LITRYN_SOURCE_LEAF_CAPACITY + 2u];
        litryn_source_child internal[LITRYN_SOURCE_INTERNAL_CAPACITY + 1u];
    } as;
} litryn_source_node;

typedef struct litryn_source_node_slab
{
    size_t used;
    litryn_source_node nodes[LITRYN_SOURCE_NODE_SLAB_CAPACITY];
} litryn_source_node_slab;

typedef struct litryn_source_node_pool
{
    litryn_vector slabs; /* litryn_source_node_slab * */
    litryn_source_node_id free_head;
    size_t live_nodes;
} litryn_source_node_pool;

struct litryn_source
{
    litryn_allocator allocator;
    unsigned char *base;
    size_t base_length;
    litryn_vector added;
    litryn_source_node_pool pool;
    litryn_source_node_id root;
    size_t length;
    litryn_u64 revision;
    const litryn_source_text *text; /* This revision's (litryn_source_text_of), or none yet. */
    litryn_source_metrics metrics;
};

typedef struct litryn_source_pool_checkpoint
{
    size_t slab_count;
    size_t last_used;
} litryn_source_pool_checkpoint;

/* What a source was before the edits tried on it. */
typedef struct litryn_source_before
{
    litryn_source_node_id root; /* LITRYN_SOURCE_NODE_NONE where they change no byte. */
    size_t length;
    litryn_u64 revision;
    litryn_vector added; /* The source's own while nothing had to grow. */
    litryn_source_pool_checkpoint pool;
    const litryn_source_text *text;
    litryn_source_metrics metrics;
} litryn_source_before;

/* As litryn_source_apply, for a while: where it succeeds the source stands at the revision the
 * edits make until litryn_source_take_back, which must follow, leaves it as it was, the room made
 * for them given back. */
litryn_result litryn_source_try(litryn_source *source, litryn_u64 expected_revision,
                                const litryn_source_edit *edits, size_t count,
                                litryn_source_before *out);
/* More edits tried of what others make, which `before` was made for: it takes all of them back. */
litryn_result litryn_source_try_on(litryn_source *source, litryn_u64 expected_revision,
                                   const litryn_source_edit *edits, size_t count,
                                   litryn_source_before *before);
void litryn_source_take_back(litryn_source *source, const litryn_source_before *before);

litryn_result litryn_source_tree_init(litryn_source *source);
void litryn_source_tree_destroy(litryn_source *source);
litryn_result litryn_source_tree_set_initial(litryn_source *source, litryn_source_piece piece);
bool litryn_source_tree_is_minimal(const litryn_source *source);
litryn_result litryn_source_tree_stage_edits(litryn_source *source, const litryn_source_edit *edits,
                                             size_t count, size_t add_start,
                                             litryn_source_node_id *out_root,
                                             litryn_source_pool_checkpoint *out_checkpoint);
void litryn_source_tree_release(litryn_source *source, litryn_source_node_id id);
void litryn_source_tree_rollback_pool(litryn_source *source,
                                      litryn_source_pool_checkpoint checkpoint);
litryn_result litryn_source_tree_check(const litryn_source *source);

#endif
