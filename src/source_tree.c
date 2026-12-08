#include "source_internal.h"

#include <assert.h>
#include <string.h>

#define LITRYN_SOURCE_LEAF_MIN (LITRYN_SOURCE_LEAF_CAPACITY / 2u)
#define LITRYN_SOURCE_INTERNAL_MIN (LITRYN_SOURCE_INTERNAL_CAPACITY / 2u)

typedef struct edit_path
{
    litryn_source_node_id nodes[LITRYN_SOURCE_MAX_HEIGHT];
    size_t children[LITRYN_SOURCE_MAX_HEIGHT];
    size_t depth;
    litryn_source_node_id leaf;
    size_t local;
} edit_path;

typedef struct invariant_state
{
    const litryn_source *source;
    unsigned char *marks;
    size_t *references;
    size_t leaf_depth;
    size_t logical_width;
    size_t logical_pieces;
    bool have_leaf_depth;
    bool have_previous;
    litryn_source_piece previous;
} invariant_state;

static litryn_result cursor_seek_tree(const litryn_source *source, litryn_source_node_id root,
                                      size_t length, size_t position, bool edit_metrics,
                                      litryn_source_cursor *out_cursor);

static void metric_increment(size_t *value)
{
#if LITRYN_ENABLE_SOURCE_METRICS
    if (*value != SIZE_MAX)
    {
        ++*value;
    }
#else
    (void)value;
#endif
}

static litryn_source_node_slab *pool_slab(const litryn_source_node_pool *pool, size_t index)
{
    litryn_source_node_slab *const *slabs = pool->slabs.data;
    return slabs[index];
}

static bool node_id_valid(const litryn_source_node_pool *pool, litryn_source_node_id id)
{
    const size_t slab = id / LITRYN_SOURCE_NODE_SLAB_CAPACITY;
    const size_t slot = id % LITRYN_SOURCE_NODE_SLAB_CAPACITY;
    return slab < pool->slabs.length && slot < pool_slab(pool, slab)->used;
}

static litryn_source_node *pool_node(litryn_source_node_pool *pool, litryn_source_node_id id)
{
    return &pool_slab(pool, id / LITRYN_SOURCE_NODE_SLAB_CAPACITY)
                ->nodes[id % LITRYN_SOURCE_NODE_SLAB_CAPACITY];
}

static const litryn_source_node *pool_node_const(const litryn_source_node_pool *pool,
                                                 litryn_source_node_id id)
{
    return &pool_slab(pool, id / LITRYN_SOURCE_NODE_SLAB_CAPACITY)
                ->nodes[id % LITRYN_SOURCE_NODE_SLAB_CAPACITY];
}

static litryn_result pool_allocate(litryn_source *source, litryn_source_node_kind kind,
                                   litryn_source_node_id *out_id)
{
    litryn_source_node_pool *pool = &source->pool;
    litryn_source_node_id id;
    litryn_source_node *node;
    if (pool->free_head != LITRYN_SOURCE_NODE_NONE)
    {
        id = pool->free_head;
        node = pool_node(pool, id);
        pool->free_head = node->next_free;
    }
    else
    {
        litryn_source_node_slab *slab;
        size_t slab_index;
        size_t slot;
        if (pool->slabs.length == 0 ||
            pool_slab(pool, pool->slabs.length - 1u)->used == LITRYN_SOURCE_NODE_SLAB_CAPACITY)
        {
            void *memory = NULL;
            litryn_result result;
            if (pool->slabs.length > (SIZE_MAX - (LITRYN_SOURCE_NODE_SLAB_CAPACITY - 1u)) /
                                         LITRYN_SOURCE_NODE_SLAB_CAPACITY)
            {
                return LITRYN_ERROR_LIMIT;
            }
            result = litryn_allocate(source->allocator, sizeof(litryn_source_node_slab),
                                     _Alignof(litryn_source_node_slab), &memory);
            if (result != LITRYN_OK)
            {
                return result;
            }
            slab = memory;
            *slab = (litryn_source_node_slab){0};
            result = litryn_vector_append(&pool->slabs, &slab, 1);
            if (result != LITRYN_OK)
            {
                litryn_deallocate(source->allocator, slab, sizeof(litryn_source_node_slab),
                                  _Alignof(litryn_source_node_slab));
                return result;
            }
            metric_increment(&source->metrics.slabs_allocated);
        }
        slab_index = pool->slabs.length - 1u;
        slab = pool_slab(pool, slab_index);
        slot = slab->used++;
        id = slab_index * LITRYN_SOURCE_NODE_SLAB_CAPACITY + slot;
        node = &slab->nodes[slot];
    }
    *node = (litryn_source_node){0};
    node->references = 1;
    node->next_free = LITRYN_SOURCE_NODE_NONE;
    node->kind = kind;
    ++pool->live_nodes;
    *out_id = id;
    return LITRYN_OK;
}

static void pool_free(litryn_source *source, litryn_source_node_id id)
{
    litryn_source_node *node = pool_node(&source->pool, id);
    assert(node->references == 0);
    *node = (litryn_source_node){
        .references = 0, .next_free = source->pool.free_head, .kind = LITRYN_SOURCE_NODE_FREE};
    source->pool.free_head = id;
    --source->pool.live_nodes;
}

static litryn_result node_retain(litryn_source *source, litryn_source_node_id id)
{
    litryn_source_node *node;
    if (!node_id_valid(&source->pool, id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    node = pool_node(&source->pool, id);
    if (node->kind == LITRYN_SOURCE_NODE_FREE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (node->references == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++node->references;
    return LITRYN_OK;
}

void litryn_source_tree_release(litryn_source *source, litryn_source_node_id id)
{
    litryn_source_node *node;
    litryn_source_node_id children[LITRYN_SOURCE_INTERNAL_CAPACITY + 1u];
    size_t count = 0;
    if (source == NULL || id == LITRYN_SOURCE_NODE_NONE)
    {
        return;
    }
    assert(node_id_valid(&source->pool, id));
    node = pool_node(&source->pool, id);
    assert(node->references != 0);
    if (--node->references != 0)
    {
        return;
    }
    if (node->kind == LITRYN_SOURCE_NODE_INTERNAL)
    {
        count = node->count;
        for (size_t i = 0; i < count; ++i)
        {
            children[i] = node->as.internal[i].node;
        }
    }
    pool_free(source, id);
    /* Recursion is bounded by LITRYN_SOURCE_MAX_HEIGHT, not subtree size. */
    for (size_t i = 0; i < count; ++i)
    {
        litryn_source_tree_release(source, children[i]);
    }
}

static litryn_result node_recalculate(litryn_source *source, litryn_source_node_id id)
{
    litryn_source_node *node = pool_node(&source->pool, id);
    size_t width = 0;
    size_t pieces = 0;
    if (node->kind == LITRYN_SOURCE_NODE_LEAF)
    {
        for (size_t i = 0; i < node->count; ++i)
        {
            if (node->as.leaf[i].length > SIZE_MAX - width)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            width += node->as.leaf[i].length;
        }
        pieces = node->count;
    }
    else
    {
        for (size_t i = 0; i < node->count; ++i)
        {
            const litryn_source_node *child =
                pool_node_const(&source->pool, node->as.internal[i].node);
            node->as.internal[i].width = child->width;
            node->as.internal[i].pieces = child->pieces;
            if (child->width > SIZE_MAX - width || child->pieces > SIZE_MAX - pieces)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            width += child->width;
            pieces += child->pieces;
        }
    }
    node->width = width;
    node->pieces = pieces;
    return LITRYN_OK;
}

static litryn_result clone_node(litryn_source *source, litryn_source_node_id old_id,
                                litryn_source_node_id *out_id)
{
    const litryn_source_node *old = pool_node_const(&source->pool, old_id);
    litryn_source_node_id id = LITRYN_SOURCE_NODE_NONE;
    litryn_source_node *node;
    litryn_result result = pool_allocate(source, old->kind, &id);
    if (result != LITRYN_OK)
    {
        return result;
    }
    node = pool_node(&source->pool, id);
    node->width = old->width;
    node->pieces = old->pieces;
    if (old->kind == LITRYN_SOURCE_NODE_LEAF)
    {
        node->count = old->count;
        memcpy(node->as.leaf, old->as.leaf, old->count * sizeof(litryn_source_piece));
        metric_increment(&source->metrics.leaves_cloned);
    }
    else
    {
        for (size_t i = 0; i < old->count; ++i)
        {
            result = node_retain(source, old->as.internal[i].node);
            if (result != LITRYN_OK)
            {
                litryn_source_tree_release(source, id);
                return result;
            }
            node->as.internal[node->count++] = old->as.internal[i];
        }
        metric_increment(&source->metrics.internal_nodes_cloned);
    }
    *out_id = id;
    return LITRYN_OK;
}

static litryn_result ensure_unique_child(litryn_source *source, litryn_source_node *parent,
                                         size_t index, litryn_source_node_id *out_id)
{
    const litryn_source_node_id old_id = parent->as.internal[index].node;
    litryn_source_node_id id;
    litryn_result result;
    if (pool_node(&source->pool, old_id)->references == 1)
    {
        *out_id = old_id;
        return LITRYN_OK;
    }
    result = clone_node(source, old_id, &id);
    if (result != LITRYN_OK)
    {
        return result;
    }
    parent->as.internal[index].node = id;
    litryn_source_tree_release(source, old_id);
    *out_id = id;
    return LITRYN_OK;
}

static size_t select_child(const litryn_source_node *node, size_t *position)
{
    size_t remaining = *position;
    assert(node->kind == LITRYN_SOURCE_NODE_INTERNAL && node->count != 0);
    for (size_t i = 0; i < node->count; ++i)
    {
        const size_t width = node->as.internal[i].width;
        if (remaining < width || (remaining == width && i + 1u == node->count))
        {
            *position = remaining;
            return i;
        }
        remaining -= width;
    }
    assert(false);
    return node->count - 1u;
}

static litryn_result unique_path(litryn_source *source, litryn_source_node_id root, size_t position,
                                 edit_path *path)
{
    litryn_source_node_id id = root;
    size_t local = position;
    *path = (edit_path){0};
    while (pool_node(&source->pool, id)->kind == LITRYN_SOURCE_NODE_INTERNAL)
    {
        litryn_source_node *node = pool_node(&source->pool, id);
        size_t child;
        litryn_source_node_id next;
        if (path->depth == LITRYN_SOURCE_MAX_HEIGHT)
        {
            return LITRYN_ERROR_LIMIT;
        }
        metric_increment(&source->metrics.edit_node_visits);
        child = select_child(node, &local);
        path->nodes[path->depth] = id;
        path->children[path->depth] = child;
        ++path->depth;
        {
            const litryn_result result = ensure_unique_child(source, node, child, &next);
            if (result != LITRYN_OK)
            {
                return result;
            }
        }
        id = next;
    }
    metric_increment(&source->metrics.edit_node_visits);
    path->leaf = id;
    path->local = local;
    return LITRYN_OK;
}

static void child_update(litryn_source *source, litryn_source_child *entry,
                         litryn_source_node_id id)
{
    const litryn_source_node *node = pool_node_const(&source->pool, id);
    entry->node = id;
    entry->width = node->width;
    entry->pieces = node->pieces;
}

static litryn_result refresh_ancestors(litryn_source *source, const edit_path *path,
                                       litryn_source_node_id child, size_t depth)
{
    for (size_t i = depth; i != 0; --i)
    {
        litryn_source_node *parent = pool_node(&source->pool, path->nodes[i - 1u]);
        child_update(source, &parent->as.internal[path->children[i - 1u]], child);
        if (node_recalculate(source, path->nodes[i - 1u]) != LITRYN_OK)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        child = path->nodes[i - 1u];
    }
    return LITRYN_OK;
}

static bool pieces_coalescible(litryn_source_piece left, litryn_source_piece right)
{
    return left.added == right.added && left.length <= SIZE_MAX - left.offset &&
           left.offset + left.length == right.offset;
}

static void append_local_piece(litryn_source *source, litryn_source_piece *pieces, size_t *count,
                               litryn_source_piece piece)
{
    if (piece.length == 0)
    {
        return;
    }
    if (*count != 0 && pieces_coalescible(pieces[*count - 1u], piece))
    {
        pieces[*count - 1u].length += piece.length;
        metric_increment(&source->metrics.coalesces);
    }
    else
    {
        pieces[(*count)++] = piece;
    }
}

static litryn_result split_leaf(litryn_source *source, litryn_source_node_id left_id,
                                litryn_source_node_id *out_right)
{
    litryn_source_node *left = pool_node(&source->pool, left_id);
    litryn_source_node_id right_id;
    litryn_source_node *right;
    const size_t left_count = left->count / 2u;
    const size_t right_count = left->count - left_count;
    litryn_result result = pool_allocate(source, LITRYN_SOURCE_NODE_LEAF, &right_id);
    if (result != LITRYN_OK)
    {
        return result;
    }
    right = pool_node(&source->pool, right_id);
    memcpy(right->as.leaf, left->as.leaf + left_count, right_count * sizeof(litryn_source_piece));
    right->count = right_count;
    left->count = left_count;
    result = node_recalculate(source, left_id);
    if (result == LITRYN_OK)
    {
        result = node_recalculate(source, right_id);
    }
    if (result != LITRYN_OK)
    {
        litryn_source_tree_release(source, right_id);
        return result;
    }
    metric_increment(&source->metrics.node_splits);
    *out_right = right_id;
    return LITRYN_OK;
}

static litryn_result split_internal(litryn_source *source, litryn_source_node_id left_id,
                                    litryn_source_node_id *out_right)
{
    litryn_source_node *left = pool_node(&source->pool, left_id);
    litryn_source_node_id right_id;
    litryn_source_node *right;
    const size_t left_count = left->count / 2u;
    const size_t right_count = left->count - left_count;
    litryn_result result = pool_allocate(source, LITRYN_SOURCE_NODE_INTERNAL, &right_id);
    if (result != LITRYN_OK)
    {
        return result;
    }
    right = pool_node(&source->pool, right_id);
    memcpy(right->as.internal, left->as.internal + left_count,
           right_count * sizeof(litryn_source_child));
    right->count = right_count;
    left->count = left_count;
    result = node_recalculate(source, left_id);
    if (result == LITRYN_OK)
    {
        result = node_recalculate(source, right_id);
    }
    if (result != LITRYN_OK)
    {
        right->count = 0;
        litryn_source_tree_release(source, right_id);
        return result;
    }
    metric_increment(&source->metrics.node_splits);
    *out_right = right_id;
    return LITRYN_OK;
}

static litryn_result insert_split_up(litryn_source *source, litryn_source_node_id *root,
                                     const edit_path *path, litryn_source_node_id left,
                                     litryn_source_node_id right)
{
    size_t level = path->depth;
    while (level != 0)
    {
        const litryn_source_node_id parent_id = path->nodes[level - 1u];
        litryn_source_node *parent = pool_node(&source->pool, parent_id);
        const size_t index = path->children[level - 1u];
        child_update(source, &parent->as.internal[index], left);
        memmove(parent->as.internal + index + 2u, parent->as.internal + index + 1u,
                (parent->count - index - 1u) * sizeof(litryn_source_child));
        child_update(source, &parent->as.internal[index + 1u], right);
        ++parent->count;
        if (node_recalculate(source, parent_id) != LITRYN_OK)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        if (parent->count <= LITRYN_SOURCE_INTERNAL_CAPACITY)
        {
            return refresh_ancestors(source, path, parent_id, level - 1u);
        }
        left = parent_id;
        {
            const litryn_result result = split_internal(source, parent_id, &right);
            if (result != LITRYN_OK)
            {
                return result;
            }
        }
        --level;
    }
    {
        litryn_source_node_id new_root;
        litryn_source_node *node;
        litryn_result result = pool_allocate(source, LITRYN_SOURCE_NODE_INTERNAL, &new_root);
        if (result != LITRYN_OK)
        {
            litryn_source_tree_release(source, right);
            return result;
        }
        node = pool_node(&source->pool, new_root);
        node->count = 2;
        child_update(source, &node->as.internal[0], left);
        child_update(source, &node->as.internal[1], right);
        result = node_recalculate(source, new_root);
        if (result != LITRYN_OK)
        {
            node->count = 1;
            litryn_source_tree_release(source, new_root);
            litryn_source_tree_release(source, right);
            return result;
        }
        *root = new_root;
        metric_increment(&source->metrics.root_splits);
    }
    return LITRYN_OK;
}

static litryn_result tree_insert_piece(litryn_source *source, litryn_source_node_id *root,
                                       size_t position, litryn_source_piece insertion)
{
    edit_path path;
    litryn_source_node *leaf;
    litryn_source_piece pieces[LITRYN_SOURCE_LEAF_CAPACITY + 2u];
    size_t count = 0;
    size_t consumed = 0;
    bool inserted = false;
    litryn_result result;
    if (insertion.length == 0)
    {
        return LITRYN_OK;
    }
    if (*root == LITRYN_SOURCE_NODE_NONE)
    {
        result = pool_allocate(source, LITRYN_SOURCE_NODE_LEAF, root);
        if (result != LITRYN_OK)
        {
            return result;
        }
        leaf = pool_node(&source->pool, *root);
        leaf->as.leaf[0] = insertion;
        leaf->count = 1;
        return node_recalculate(source, *root);
    }
    result = unique_path(source, *root, position, &path);
    if (result != LITRYN_OK)
    {
        return result;
    }
    leaf = pool_node(&source->pool, path.leaf);
    assert(leaf->count <= LITRYN_SOURCE_LEAF_CAPACITY);
    for (size_t i = 0; i < leaf->count; ++i)
    {
        const litryn_source_piece piece = leaf->as.leaf[i];
        const size_t end = consumed + piece.length;
        metric_increment(&source->metrics.edit_piece_inspections);
        if (!inserted && path.local <= end)
        {
            const size_t offset = path.local - consumed;
            litryn_source_piece left = piece;
            litryn_source_piece right = piece;
            left.length = offset;
            right.offset += offset;
            right.length -= offset;
            append_local_piece(source, pieces, &count, left);
            append_local_piece(source, pieces, &count, insertion);
            append_local_piece(source, pieces, &count, right);
            inserted = true;
        }
        else
        {
            append_local_piece(source, pieces, &count, piece);
        }
        consumed = end;
    }
    if (!inserted)
    {
        append_local_piece(source, pieces, &count, insertion);
    }
    memcpy(leaf->as.leaf, pieces, count * sizeof(litryn_source_piece));
    leaf->count = count;
    result = node_recalculate(source, path.leaf);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (count <= LITRYN_SOURCE_LEAF_CAPACITY)
    {
        return refresh_ancestors(source, &path, path.leaf, path.depth);
    }
    {
        litryn_source_node_id right;
        result = split_leaf(source, path.leaf, &right);
        if (result != LITRYN_OK)
        {
            return result;
        }
        return insert_split_up(source, root, &path, path.leaf, right);
    }
}

static void remove_child_entry(litryn_source_node *parent, size_t index)
{
    memmove(parent->as.internal + index, parent->as.internal + index + 1u,
            (parent->count - index - 1u) * sizeof(litryn_source_child));
    --parent->count;
}

static litryn_result merge_nodes(litryn_source *source, litryn_source_node_id left_id,
                                 litryn_source_node_id right_id)
{
    litryn_source_node *left = pool_node(&source->pool, left_id);
    litryn_source_node *right = pool_node(&source->pool, right_id);
    assert(left->kind == right->kind);
    if (left->kind == LITRYN_SOURCE_NODE_LEAF)
    {
        for (size_t i = 0; i < right->count; ++i)
        {
            append_local_piece(source, left->as.leaf, &left->count, right->as.leaf[i]);
        }
    }
    else
    {
        memcpy(left->as.internal + left->count, right->as.internal,
               right->count * sizeof(litryn_source_child));
        left->count += right->count;
        right->count = 0; /* Transfer edge ownership before releasing the node. */
    }
    if (node_recalculate(source, left_id) != LITRYN_OK)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_source_tree_release(source, right_id);
    metric_increment(&source->metrics.node_merges);
    return LITRYN_OK;
}

static litryn_result redistribute_nodes(litryn_source *source, litryn_source_node_id left_id,
                                        litryn_source_node_id right_id)
{
    litryn_source_node *left = pool_node(&source->pool, left_id);
    litryn_source_node *right = pool_node(&source->pool, right_id);
    const size_t total = left->count + right->count;
    const size_t left_count = total / 2u;

#if LITRYN_SOURCE_LEAF_CAPACITY == LITRYN_SOURCE_INTERNAL_CAPACITY
    assert(left->kind == right->kind && total > LITRYN_SOURCE_LEAF_CAPACITY);
#else
    assert(left->kind == right->kind &&
           total > (left->kind == LITRYN_SOURCE_NODE_LEAF ? LITRYN_SOURCE_LEAF_CAPACITY
                                                          : LITRYN_SOURCE_INTERNAL_CAPACITY));
#endif
    if (left->kind == LITRYN_SOURCE_NODE_LEAF)
    {
        litryn_source_piece pieces[2u * LITRYN_SOURCE_LEAF_CAPACITY];
        size_t count = 0;
        for (size_t i = 0; i < left->count; ++i)
        {
            append_local_piece(source, pieces, &count, left->as.leaf[i]);
        }
        for (size_t i = 0; i < right->count; ++i)
        {
            append_local_piece(source, pieces, &count, right->as.leaf[i]);
        }
        {
            const size_t balanced_left = count / 2u;
            memcpy(left->as.leaf, pieces, balanced_left * sizeof(litryn_source_piece));
            memcpy(right->as.leaf, pieces + balanced_left,
                   (count - balanced_left) * sizeof(litryn_source_piece));
            left->count = balanced_left;
            right->count = count - balanced_left;
        }
    }
    else
    {
        litryn_source_child children[2u * LITRYN_SOURCE_INTERNAL_CAPACITY];
        memcpy(children, left->as.internal, left->count * sizeof(litryn_source_child));
        memcpy(children + left->count, right->as.internal,
               right->count * sizeof(litryn_source_child));
        memcpy(left->as.internal, children, left_count * sizeof(litryn_source_child));
        memcpy(right->as.internal, children + left_count,
               (total - left_count) * sizeof(litryn_source_child));
        left->count = left_count;
        right->count = total - left_count;
    }
    if (node_recalculate(source, left_id) != LITRYN_OK ||
        node_recalculate(source, right_id) != LITRYN_OK)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    metric_increment(&source->metrics.redistributions);
    return LITRYN_OK;
}

static size_t minimum_count(const litryn_source_node *node)
{
#if LITRYN_SOURCE_LEAF_MIN == LITRYN_SOURCE_INTERNAL_MIN
    (void)node;
    return LITRYN_SOURCE_LEAF_MIN;
#else
    return node->kind == LITRYN_SOURCE_NODE_LEAF ? LITRYN_SOURCE_LEAF_MIN
                                                 : LITRYN_SOURCE_INTERNAL_MIN;
#endif
}

static size_t maximum_count(const litryn_source_node *node)
{
#if LITRYN_SOURCE_LEAF_CAPACITY == LITRYN_SOURCE_INTERNAL_CAPACITY
    (void)node;
    return LITRYN_SOURCE_LEAF_CAPACITY;
#else
    return node->kind == LITRYN_SOURCE_NODE_LEAF ? LITRYN_SOURCE_LEAF_CAPACITY
                                                 : LITRYN_SOURCE_INTERNAL_CAPACITY;
#endif
}

static litryn_result collapse_root(litryn_source *source, litryn_source_node_id *root)
{
    while (*root != LITRYN_SOURCE_NODE_NONE)
    {
        litryn_source_node *node = pool_node(&source->pool, *root);
        if (node->kind == LITRYN_SOURCE_NODE_LEAF && node->count == 0)
        {
            const litryn_source_node_id old = *root;
            *root = LITRYN_SOURCE_NODE_NONE;
            litryn_source_tree_release(source, old);
            metric_increment(&source->metrics.root_collapses);
        }
        else if (node->kind == LITRYN_SOURCE_NODE_INTERNAL && node->count <= 1u)
        {
            const litryn_source_node_id old = *root;
            const litryn_source_node_id child =
                node->count == 0 ? LITRYN_SOURCE_NODE_NONE : node->as.internal[0].node;
            node->count = 0; /* Transfer the sole edge to root ownership. */
            *root = child;
            litryn_source_tree_release(source, old);
            metric_increment(&source->metrics.root_collapses);
        }
        else
        {
            break;
        }
    }
    return LITRYN_OK;
}

static litryn_result rebalance_after_delete(litryn_source *source, litryn_source_node_id *root,
                                            edit_path *path)
{
    size_t level = path->depth;
    litryn_source_node_id current = path->leaf;
    while (true)
    {
        litryn_source_node *node = pool_node(&source->pool, current);
        if (level == 0)
        {
            return collapse_root(source, root);
        }
        if (node->count >= minimum_count(node))
        {
            return refresh_ancestors(source, path, current, level);
        }
        {
            const litryn_source_node_id parent_id = path->nodes[level - 1u];
            litryn_source_node *parent = pool_node(&source->pool, parent_id);
            size_t index = path->children[level - 1u];
            size_t sibling_index = index != 0 ? index - 1u : index + 1u;
            litryn_source_node_id sibling_id;
            litryn_source_node *sibling;
            litryn_result result;
            child_update(source, &parent->as.internal[index], current);
            if (node_recalculate(source, parent_id) != LITRYN_OK)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            if (parent->count < 2u)
            {
                current = parent_id;
                --level;
                continue;
            }
            result = ensure_unique_child(source, parent, sibling_index, &sibling_id);
            if (result != LITRYN_OK)
            {
                return result;
            }
            sibling = pool_node(&source->pool, sibling_id);
            if (node->count + sibling->count <= maximum_count(node))
            {
                if (sibling_index < index)
                {
                    result = merge_nodes(source, sibling_id, current);
                    if (result != LITRYN_OK)
                    {
                        return result;
                    }
                    remove_child_entry(parent, index);
                }
                else
                {
                    result = merge_nodes(source, current, sibling_id);
                    if (result != LITRYN_OK)
                    {
                        return result;
                    }
                    remove_child_entry(parent, sibling_index);
                }
                if (node_recalculate(source, parent_id) != LITRYN_OK)
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
                current = parent_id;
                --level;
            }
            else
            {
                const litryn_source_node_id left = sibling_index < index ? sibling_id : current;
                const litryn_source_node_id right = sibling_index < index ? current : sibling_id;
                result = redistribute_nodes(source, left, right);
                if (result != LITRYN_OK)
                {
                    return result;
                }
                child_update(source,
                             &parent->as.internal[sibling_index < index ? sibling_index : index],
                             left);
                child_update(source,
                             &parent->as.internal[sibling_index < index ? index : sibling_index],
                             right);
                if (node_recalculate(source, parent_id) != LITRYN_OK)
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
                return refresh_ancestors(source, path, parent_id, level - 1u);
            }
        }
    }
}

static litryn_result tree_delete_subtree(litryn_source *source, litryn_source_node_id *root,
                                         size_t position, size_t *remaining, bool *deleted)
{
    edit_path path = {0};
    litryn_source_node_id id = *root;
    size_t local = position;
    *deleted = false;
    while (pool_node(&source->pool, id)->kind == LITRYN_SOURCE_NODE_INTERNAL)
    {
        litryn_source_node *node = pool_node(&source->pool, id);
        litryn_source_node_id child_id = LITRYN_SOURCE_NODE_NONE;
        size_t child = SIZE_MAX;
        size_t child_start = 0;
        size_t descend_start = 0;
        size_t range_end = node->width - local < *remaining ? node->width : local + *remaining;
        litryn_result result;
        if (path.depth == LITRYN_SOURCE_MAX_HEIGHT)
        {
            return LITRYN_ERROR_LIMIT;
        }
        metric_increment(&source->metrics.edit_node_visits);
        for (size_t i = 0; i < node->count; ++i)
        {
            const size_t child_end = child_start + node->as.internal[i].width;
            if (child_start >= local && child_end <= range_end)
            {
                const size_t width = node->as.internal[i].width;
                child_id = node->as.internal[i].node;
                remove_child_entry(node, i);
                litryn_source_tree_release(source, child_id);
                result = node_recalculate(source, id);
                if (result != LITRYN_OK)
                {
                    return result;
                }
                *remaining -= width;
                path.leaf = id;
                path.local = 0;
                *deleted = true;
                return rebalance_after_delete(source, root, &path);
            }
            if (child == SIZE_MAX && child_end > local && child_start < range_end &&
                pool_node(&source->pool, node->as.internal[i].node)->kind ==
                    LITRYN_SOURCE_NODE_INTERNAL)
            {
                child = i;
                descend_start = child_start;
            }
            child_start = child_end;
        }
        if (child == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        path.nodes[path.depth] = id;
        path.children[path.depth] = child;
        ++path.depth;
        local = local > descend_start ? local - descend_start : 0;
        result = ensure_unique_child(source, node, child, &child_id);
        if (result != LITRYN_OK)
        {
            return result;
        }
        id = child_id;
    }
    return LITRYN_OK;
}

static litryn_result tree_delete_local(litryn_source *source, litryn_source_node_id *root,
                                       size_t position, size_t *remaining)
{
    edit_path path;
    litryn_source_node *leaf;
    litryn_source_piece pieces[LITRYN_SOURCE_LEAF_CAPACITY + 1u];
    size_t count = 0;
    size_t logical = 0;
    size_t deleted;
    litryn_result result = unique_path(source, *root, position, &path);
    if (result != LITRYN_OK)
    {
        return result;
    }
    leaf = pool_node(&source->pool, path.leaf);
    assert(leaf->count <= LITRYN_SOURCE_LEAF_CAPACITY);
    deleted = *remaining < leaf->width - path.local ? *remaining : leaf->width - path.local;
    assert(deleted != 0);
    for (size_t i = 0; i < leaf->count; ++i)
    {
        const litryn_source_piece piece = leaf->as.leaf[i];
        const size_t piece_start = logical;
        const size_t piece_end = logical + piece.length;
        const size_t delete_end = path.local + deleted;
        metric_increment(&source->metrics.edit_piece_inspections);
        if (piece_end <= path.local || piece_start >= delete_end)
        {
            append_local_piece(source, pieces, &count, piece);
        }
        else
        {
            if (piece_start < path.local)
            {
                litryn_source_piece prefix = piece;
                prefix.length = path.local - piece_start;
                append_local_piece(source, pieces, &count, prefix);
            }
            if (piece_end > delete_end)
            {
                litryn_source_piece suffix = piece;
                const size_t removed_prefix = delete_end - piece_start;
                suffix.offset += removed_prefix;
                suffix.length -= removed_prefix;
                append_local_piece(source, pieces, &count, suffix);
            }
        }
        logical = piece_end;
    }
    memcpy(leaf->as.leaf, pieces, count * sizeof(litryn_source_piece));
    leaf->count = count;
    result = node_recalculate(source, path.leaf);
    if (result != LITRYN_OK)
    {
        return result;
    }
    *remaining -= deleted;
    if (count > LITRYN_SOURCE_LEAF_CAPACITY)
    {
        litryn_source_node_id right;
        result = split_leaf(source, path.leaf, &right);
        if (result != LITRYN_OK)
        {
            return result;
        }
        return insert_split_up(source, root, &path, path.leaf, right);
    }
    return rebalance_after_delete(source, root, &path);
}

static litryn_result tree_delete_range(litryn_source *source, litryn_source_node_id *root,
                                       size_t position, size_t length)
{
    while (length != 0)
    {
        bool deleted_subtree = false;
        litryn_result result = LITRYN_OK;
        if (length > LITRYN_SOURCE_LEAF_CAPACITY)
        {
            result = tree_delete_subtree(source, root, position, &length, &deleted_subtree);
        }
        if (result == LITRYN_OK && !deleted_subtree)
        {
            result = tree_delete_local(source, root, position, &length);
        }
        if (result != LITRYN_OK)
        {
            return result;
        }
    }
    return LITRYN_OK;
}

static litryn_result find_boundary_pieces(const litryn_source *source, litryn_source_node_id root,
                                          size_t boundary, litryn_source_piece *left,
                                          litryn_source_piece *right, bool *coalescible)
{
    litryn_source_cursor before;
    litryn_source_cursor after;
    const litryn_source_node *leaf;
    if (boundary == 0 || root == LITRYN_SOURCE_NODE_NONE ||
        boundary == pool_node_const(&source->pool, root)->width)
    {
        *coalescible = false;
        return LITRYN_OK;
    }
    if (cursor_seek_tree(source, root, pool_node_const(&source->pool, root)->width, boundary - 1u,
                         true, &before) != LITRYN_OK ||
        cursor_seek_tree(source, root, pool_node_const(&source->pool, root)->width, boundary, true,
                         &after) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    leaf = pool_node_const(&source->pool, before.leaf);
    *left = leaf->as.leaf[before.piece];
    leaf = pool_node_const(&source->pool, after.leaf);
    *right = leaf->as.leaf[after.piece];
    *coalescible = before.piece_offset + 1u == left->length && after.piece_offset == 0 &&
                   pieces_coalescible(*left, *right);
    return LITRYN_OK;
}

static litryn_result remove_piece_at(litryn_source *source, litryn_source_node_id *root,
                                     size_t position, litryn_source_piece *out_piece)
{
    edit_path path;
    litryn_source_node *leaf;
    size_t logical = 0;
    size_t index = 0;
    litryn_result result = unique_path(source, *root, position, &path);
    if (result != LITRYN_OK)
    {
        return result;
    }
    leaf = pool_node(&source->pool, path.leaf);
    while (index < leaf->count && logical < path.local)
    {
        logical += leaf->as.leaf[index].length;
        ++index;
    }
    if (logical != path.local || index == leaf->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_piece = leaf->as.leaf[index];
    memmove(leaf->as.leaf + index, leaf->as.leaf + index + 1u,
            (leaf->count - index - 1u) * sizeof(litryn_source_piece));
    --leaf->count;
    result = node_recalculate(source, path.leaf);
    if (result != LITRYN_OK)
    {
        return result;
    }
    return rebalance_after_delete(source, root, &path);
}

static litryn_result extend_piece_before(litryn_source *source, litryn_source_node_id root,
                                         size_t boundary, size_t amount)
{
    edit_path path;
    litryn_source_node *leaf;
    size_t logical = 0;
    litryn_result result = unique_path(source, root, boundary - 1u, &path);
    if (result != LITRYN_OK)
    {
        return result;
    }
    leaf = pool_node(&source->pool, path.leaf);
    for (size_t i = 0; i < leaf->count; ++i)
    {
        const size_t end = logical + leaf->as.leaf[i].length;
        if (path.local < end)
        {
            if (path.local + 1u != end || amount > SIZE_MAX - leaf->as.leaf[i].length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            leaf->as.leaf[i].length += amount;
            if (node_recalculate(source, path.leaf) != LITRYN_OK)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            return refresh_ancestors(source, &path, path.leaf, path.depth);
        }
        logical = end;
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result coalesce_boundary(litryn_source *source, litryn_source_node_id *root,
                                       size_t boundary)
{
    litryn_source_piece left;
    litryn_source_piece right;
    litryn_source_piece removed;
    bool coalescible;
    litryn_result result =
        find_boundary_pieces(source, *root, boundary, &left, &right, &coalescible);
    if (result != LITRYN_OK || !coalescible)
    {
        return result;
    }
    result = remove_piece_at(source, root, boundary, &removed);
    if (result != LITRYN_OK)
    {
        return result;
    }
    assert(removed.added == right.added && removed.offset == right.offset &&
           removed.length == right.length);
    result = extend_piece_before(source, *root, boundary, removed.length);
    if (result == LITRYN_OK)
    {
        metric_increment(&source->metrics.coalesces);
    }
    return result;
}

litryn_result litryn_source_tree_init(litryn_source *source)
{
    source->root = LITRYN_SOURCE_NODE_NONE;
    source->pool.free_head = LITRYN_SOURCE_NODE_NONE;
    return litryn_vector_init(&source->pool.slabs, source->allocator,
                              sizeof(litryn_source_node_slab *),
                              _Alignof(litryn_source_node_slab *));
}

void litryn_source_tree_destroy(litryn_source *source)
{
    if (source == NULL)
    {
        return;
    }
    for (size_t i = 0; i < source->pool.slabs.length; ++i)
    {
        litryn_deallocate(source->allocator, pool_slab(&source->pool, i),
                          sizeof(litryn_source_node_slab), _Alignof(litryn_source_node_slab));
    }
    litryn_vector_destroy(&source->pool.slabs);
    source->pool = (litryn_source_node_pool){0};
    source->root = LITRYN_SOURCE_NODE_NONE;
}

litryn_result litryn_source_tree_set_initial(litryn_source *source, litryn_source_piece piece)
{
    litryn_source_node *node;
    litryn_result result;
    if (piece.length == 0)
    {
        return LITRYN_OK;
    }
    result = pool_allocate(source, LITRYN_SOURCE_NODE_LEAF, &source->root);
    if (result != LITRYN_OK)
    {
        return result;
    }
    node = pool_node(&source->pool, source->root);
    node->as.leaf[0] = piece;
    node->count = 1;
    return node_recalculate(source, source->root);
}

bool litryn_source_tree_is_minimal(const litryn_source *source)
{
    const litryn_source_node_slab *slab;
    const litryn_source_node *root;
    const litryn_source_piece *piece;
    if (source == NULL)
    {
        return false;
    }
    if (source->length == 0)
    {
        return source->root == LITRYN_SOURCE_NODE_NONE && source->pool.slabs.length == 0 &&
               source->pool.slabs.capacity == 0 && source->pool.slabs.data == NULL &&
               source->pool.live_nodes == 0 && source->pool.free_head == LITRYN_SOURCE_NODE_NONE;
    }
    if (source->root != 0 || source->pool.slabs.length != 1u || source->pool.live_nodes != 1u ||
        source->pool.free_head != LITRYN_SOURCE_NODE_NONE || source->base == NULL ||
        source->base_length < source->length)
    {
        return false;
    }
    slab = pool_slab(&source->pool, 0);
    if (slab->used != 1u)
    {
        return false;
    }
    root = &slab->nodes[0];
    if (root->kind != LITRYN_SOURCE_NODE_LEAF || root->references != 1u || root->count != 1u ||
        root->width != source->length || root->pieces != 1u)
    {
        return false;
    }
    piece = &root->as.leaf[0];
    return !piece->added && piece->offset == 0 && piece->length == source->length;
}

static litryn_source_pool_checkpoint pool_checkpoint(const litryn_source *source)
{
    litryn_source_pool_checkpoint checkpoint = {
        .slab_count = source->pool.slabs.length,
        .last_used = 0,
    };
    if (checkpoint.slab_count != 0)
    {
        checkpoint.last_used = pool_slab(&source->pool, checkpoint.slab_count - 1u)->used;
    }
    return checkpoint;
}

void litryn_source_tree_rollback_pool(litryn_source *source,
                                      litryn_source_pool_checkpoint checkpoint)
{
    litryn_source_node_pool *pool = &source->pool;
    for (size_t i = checkpoint.slab_count; i < pool->slabs.length; ++i)
    {
        litryn_source_node_slab *slab = pool_slab(pool, i);
        for (size_t j = 0; j < slab->used; ++j)
        {
            assert(slab->nodes[j].references == 0);
        }
        litryn_deallocate(source->allocator, slab, sizeof(*slab),
                          _Alignof(litryn_source_node_slab));
    }
    pool->slabs.length = checkpoint.slab_count;
    if (checkpoint.slab_count != 0)
    {
        litryn_source_node_slab *last = pool_slab(pool, checkpoint.slab_count - 1u);
        for (size_t i = checkpoint.last_used; i < last->used; ++i)
        {
            assert(last->nodes[i].references == 0);
            last->nodes[i] = (litryn_source_node){0};
        }
        last->used = checkpoint.last_used;
    }
    pool->free_head = LITRYN_SOURCE_NODE_NONE;
    pool->live_nodes = 0;
    for (size_t slab_index = pool->slabs.length; slab_index != 0; --slab_index)
    {
        litryn_source_node_slab *slab = pool_slab(pool, slab_index - 1u);
        for (size_t slot = slab->used; slot != 0; --slot)
        {
            litryn_source_node *node = &slab->nodes[slot - 1u];
            const litryn_source_node_id id =
                (slab_index - 1u) * LITRYN_SOURCE_NODE_SLAB_CAPACITY + slot - 1u;
            if (node->references == 0)
            {
                node->kind = LITRYN_SOURCE_NODE_FREE;
                node->next_free = pool->free_head;
                pool->free_head = id;
            }
            else
            {
                ++pool->live_nodes;
            }
        }
    }
    if (checkpoint.slab_count == 0)
    {
        litryn_vector_destroy(&pool->slabs);
        (void)litryn_vector_init(&pool->slabs, source->allocator, sizeof(litryn_source_node_slab *),
                                 _Alignof(litryn_source_node_slab *));
    }
}

size_t litryn_source_tree_piece_count(const litryn_source *source)
{
    return source == NULL || source->root == LITRYN_SOURCE_NODE_NONE
               ? 0
               : pool_node_const(&source->pool, source->root)->pieces;
}

litryn_result litryn_source_tree_stage_edits(litryn_source *source, const litryn_source_edit *edits,
                                             size_t count, size_t add_start,
                                             litryn_source_node_id *out_root,
                                             litryn_source_pool_checkpoint *out_checkpoint)
{
    litryn_source_node_id root = LITRYN_SOURCE_NODE_NONE;
    litryn_source_pool_checkpoint checkpoint = pool_checkpoint(source);
    size_t add_end = add_start;
    litryn_result result = LITRYN_OK;
    for (size_t i = 0; i < count; ++i)
    {
        if (edits[i].insert_length > SIZE_MAX - add_end)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        add_end += edits[i].insert_length;
    }
    if (source->root != LITRYN_SOURCE_NODE_NONE)
    {
        result = clone_node(source, source->root, &root);
        if (result != LITRYN_OK)
        {
            litryn_source_tree_rollback_pool(source, checkpoint);
            return result;
        }
    }
    for (size_t i = count; i != 0; --i)
    {
        const litryn_source_edit *edit = &edits[i - 1u];
        litryn_source_piece insertion;
        add_end -= edit->insert_length;
        if (edit->delete_length != 0)
        {
            result = tree_delete_range(source, &root, edit->start, edit->delete_length);
        }
        if (result == LITRYN_OK && edit->insert_length != 0)
        {
            insertion = (litryn_source_piece){
                .offset = add_end,
                .length = edit->insert_length,
                .added = true,
            };
            result = tree_insert_piece(source, &root, edit->start, insertion);
        }
        if (result == LITRYN_OK && root != LITRYN_SOURCE_NODE_NONE)
        {
            result = coalesce_boundary(source, &root, edit->start);
        }
        if (result == LITRYN_OK && edit->insert_length != 0 &&
            edit->start <= pool_node_const(&source->pool, root)->width - edit->insert_length)
        {
            result = coalesce_boundary(source, &root, edit->start + edit->insert_length);
        }
        if (result != LITRYN_OK)
        {
            litryn_source_tree_release(source, root);
            litryn_source_tree_rollback_pool(source, checkpoint);
            return result;
        }
    }
    *out_root = root;
    *out_checkpoint = checkpoint;
    return LITRYN_OK;
}

static litryn_result cursor_seek_tree(const litryn_source *source, litryn_source_node_id root,
                                      size_t length, size_t position, bool edit_metrics,
                                      litryn_source_cursor *out_cursor)
{
    litryn_source_cursor cursor = {0};
    litryn_source *metrics_source = (litryn_source *)source;
    litryn_source_node_id id;
    size_t local;
    if (source == NULL || out_cursor == NULL || position > length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    cursor.source = source;
    cursor.leaf = LITRYN_SOURCE_NODE_NONE;
    cursor.position = position;
    if (position == length || root == LITRYN_SOURCE_NODE_NONE)
    {
        *out_cursor = cursor;
        return LITRYN_OK;
    }
    id = root;
    local = position;
    while (pool_node_const(&source->pool, id)->kind == LITRYN_SOURCE_NODE_INTERNAL)
    {
        const litryn_source_node *node = pool_node_const(&source->pool, id);
        size_t child;
        if (cursor.depth == LITRYN_SOURCE_MAX_HEIGHT)
        {
            return LITRYN_ERROR_LIMIT;
        }
        metric_increment(edit_metrics ? &metrics_source->metrics.edit_node_visits
                                      : &metrics_source->metrics.read_node_visits);
        child = select_child(node, &local);
        cursor.path[cursor.depth] = id;
        cursor.child[cursor.depth] = child;
        ++cursor.depth;
        id = node->as.internal[child].node;
    }
    metric_increment(edit_metrics ? &metrics_source->metrics.edit_node_visits
                                  : &metrics_source->metrics.read_node_visits);
    if (!edit_metrics)
    {
        metric_increment(&metrics_source->metrics.read_leaf_visits);
    }
    cursor.leaf = id;
    {
        const litryn_source_node *leaf = pool_node_const(&source->pool, id);
        size_t piece = 0;
        while (piece < leaf->count && local >= leaf->as.leaf[piece].length)
        {
            if (edit_metrics)
            {
                metric_increment(&metrics_source->metrics.edit_piece_inspections);
            }
            local -= leaf->as.leaf[piece].length;
            ++piece;
        }
        if (edit_metrics)
        {
            metric_increment(&metrics_source->metrics.edit_piece_inspections);
        }
        assert(piece < leaf->count);
        cursor.piece = piece;
        cursor.piece_offset = local;
    }
    *out_cursor = cursor;
    return LITRYN_OK;
}

litryn_result litryn_source_cursor_seek(const litryn_source *source, size_t position,
                                        litryn_source_cursor *out_cursor)
{
    return source == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                          : cursor_seek_tree(source, source->root, source->length, position, false,
                                             out_cursor);
}

bool litryn_source_cursor_span(const litryn_source_cursor *cursor, const unsigned char **out_bytes,
                               size_t *out_length)
{
    const litryn_source_node *leaf;
    const litryn_source_piece *piece;
    const unsigned char *backing;
    if (cursor == NULL || out_bytes == NULL || out_length == NULL ||
        cursor->leaf == LITRYN_SOURCE_NODE_NONE)
    {
        return false;
    }
    leaf = pool_node_const(&cursor->source->pool, cursor->leaf);
    piece = &leaf->as.leaf[cursor->piece];
    backing = piece->added ? cursor->source->added.data : cursor->source->base;
    *out_bytes = backing + piece->offset + cursor->piece_offset;
    *out_length = piece->length - cursor->piece_offset;
    return true;
}

static bool cursor_next_leaf(litryn_source_cursor *cursor)
{
    while (cursor->depth != 0)
    {
        const size_t level = cursor->depth - 1u;
        const litryn_source_node *parent =
            pool_node_const(&cursor->source->pool, cursor->path[level]);
        metric_increment(&((litryn_source *)cursor->source)->metrics.read_node_visits);
        if (cursor->child[level] + 1u < parent->count)
        {
            litryn_source_node_id id;
            ++cursor->child[level];
            id = parent->as.internal[cursor->child[level]].node;
            cursor->depth = level + 1u;
            while (pool_node_const(&cursor->source->pool, id)->kind == LITRYN_SOURCE_NODE_INTERNAL)
            {
                const litryn_source_node *node = pool_node_const(&cursor->source->pool, id);
                if (cursor->depth == LITRYN_SOURCE_MAX_HEIGHT)
                {
                    return false;
                }
                cursor->path[cursor->depth] = id;
                cursor->child[cursor->depth] = 0;
                ++cursor->depth;
                metric_increment(&((litryn_source *)cursor->source)->metrics.read_node_visits);
                id = node->as.internal[0].node;
            }
            metric_increment(&((litryn_source *)cursor->source)->metrics.read_node_visits);
            cursor->leaf = id;
            cursor->piece = 0;
            cursor->piece_offset = 0;
            metric_increment(&((litryn_source *)cursor->source)->metrics.read_leaf_visits);
            return true;
        }
        --cursor->depth;
    }
    cursor->leaf = LITRYN_SOURCE_NODE_NONE;
    cursor->piece = 0;
    cursor->piece_offset = 0;
    return false;
}

void litryn_source_cursor_advance(litryn_source_cursor *cursor, size_t length)
{
    assert(cursor != NULL && length <= cursor->source->length - cursor->position);
    while (length != 0)
    {
        const litryn_source_node *leaf = pool_node_const(&cursor->source->pool, cursor->leaf);
        const size_t available = leaf->as.leaf[cursor->piece].length - cursor->piece_offset;
        const size_t take = length < available ? length : available;
        cursor->piece_offset += take;
        cursor->position += take;
        length -= take;
        if (take == available)
        {
            ++cursor->piece;
            cursor->piece_offset = 0;
            if (cursor->piece == leaf->count)
            {
                (void)cursor_next_leaf(cursor);
            }
        }
    }
}

static litryn_result invariant_node(invariant_state *state, litryn_source_node_id id, size_t depth,
                                    bool root, size_t *out_width, size_t *out_pieces)
{
    const litryn_source_node *node;
    size_t width = 0;
    size_t pieces = 0;
    if (!node_id_valid(&state->source->pool, id) || state->marks[id] != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    state->marks[id] = 1;
    node = pool_node_const(&state->source->pool, id);
    if (node->references == 0 ||
        (node->kind != LITRYN_SOURCE_NODE_LEAF && node->kind != LITRYN_SOURCE_NODE_INTERNAL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (node->kind == LITRYN_SOURCE_NODE_LEAF)
    {
        if (node->count == 0 || node->count > LITRYN_SOURCE_LEAF_CAPACITY ||
            (!root && node->count < LITRYN_SOURCE_LEAF_MIN))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (state->have_leaf_depth && state->leaf_depth != depth)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        state->leaf_depth = depth;
        state->have_leaf_depth = true;
        for (size_t i = 0; i < node->count; ++i)
        {
            const litryn_source_piece piece = node->as.leaf[i];
            const size_t backing =
                piece.added ? state->source->added.length : state->source->base_length;
            if (piece.length == 0 || piece.offset > backing ||
                piece.length > backing - piece.offset || piece.length > SIZE_MAX - width)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (state->have_previous && pieces_coalescible(state->previous, piece))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            state->previous = piece;
            state->have_previous = true;
            width += piece.length;
            ++pieces;
        }
    }
    else
    {
        if (depth == LITRYN_SOURCE_MAX_HEIGHT || node->count > LITRYN_SOURCE_INTERNAL_CAPACITY ||
            (root ? node->count < 2u : node->count < LITRYN_SOURCE_INTERNAL_MIN))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < node->count; ++i)
        {
            size_t child_width;
            size_t child_pieces;
            litryn_result result = invariant_node(state, node->as.internal[i].node, depth + 1u,
                                                  false, &child_width, &child_pieces);
            if (result != LITRYN_OK || child_width != node->as.internal[i].width ||
                child_pieces != node->as.internal[i].pieces || child_width > SIZE_MAX - width ||
                child_pieces > SIZE_MAX - pieces)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            width += child_width;
            pieces += child_pieces;
        }
    }
    if (width != node->width || pieces != node->pieces)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    state->marks[id] = 2;
    *out_width = width;
    *out_pieces = pieces;
    return LITRYN_OK;
}

litryn_result litryn_source_tree_check(const litryn_source *source)
{
    invariant_state state = {0};
    void *mark_memory = NULL;
    void *reference_memory = NULL;
    size_t slots;
    size_t width = 0;
    size_t pieces = 0;
    litryn_result result;
    if (source == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_tree_is_minimal(source))
    {
        return LITRYN_OK;
    }
    if (source->pool.slabs.length > SIZE_MAX / LITRYN_SOURCE_NODE_SLAB_CAPACITY)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    slots = source->pool.slabs.length * LITRYN_SOURCE_NODE_SLAB_CAPACITY;
    if (slots != 0)
    {
        result = litryn_allocate(litryn_allocator_system(), slots, 1, &mark_memory);
        if (result != LITRYN_OK)
        {
            return result;
        }
        if (slots > SIZE_MAX / sizeof(size_t))
        {
            litryn_deallocate(litryn_allocator_system(), mark_memory, slots, 1);
            return LITRYN_ERROR_OVERFLOW;
        }
        result = litryn_allocate(litryn_allocator_system(), slots * sizeof(size_t),
                                 _Alignof(size_t), &reference_memory);
        if (result != LITRYN_OK)
        {
            litryn_deallocate(litryn_allocator_system(), mark_memory, slots, 1);
            return result;
        }
        memset(mark_memory, 0, slots);
        memset(reference_memory, 0, slots * sizeof(size_t));
        state.marks = mark_memory;
        state.references = reference_memory;
    }
    state.source = source;
    if (source->root == LITRYN_SOURCE_NODE_NONE)
    {
        result = source->length == 0 && source->pool.live_nodes == 0
                     ? LITRYN_OK
                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else
    {
        if (state.references == NULL || source->root >= slots)
        {
            result = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        state.references[source->root] = 1;
        for (size_t slab_index = 0; slab_index < source->pool.slabs.length; ++slab_index)
        {
            const litryn_source_node_slab *slab = pool_slab(&source->pool, slab_index);
            for (size_t slot = 0; slot < slab->used; ++slot)
            {
                const litryn_source_node *node = &slab->nodes[slot];
                if (node->references == 0 || node->kind != LITRYN_SOURCE_NODE_INTERNAL)
                {
                    continue;
                }
                for (size_t i = 0; i < node->count; ++i)
                {
                    const litryn_source_node_id child = node->as.internal[i].node;
                    if (!node_id_valid(&source->pool, child) || state.references[child] == SIZE_MAX)
                    {
                        result = LITRYN_ERROR_INVALID_ARGUMENT;
                        goto done;
                    }
                    ++state.references[child];
                }
            }
        }
        result = invariant_node(&state, source->root, 0, true, &width, &pieces);
        if (result == LITRYN_OK && (width != source->length ||
                                    pieces != pool_node_const(&source->pool, source->root)->pieces))
        {
            result = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (result == LITRYN_OK && slots != 0)
    {
        size_t live = 0;
        for (size_t slab_index = 0; slab_index < source->pool.slabs.length; ++slab_index)
        {
            const litryn_source_node_slab *slab = pool_slab(&source->pool, slab_index);
            for (size_t slot = 0; slot < slab->used; ++slot)
            {
                const litryn_source_node *node = &slab->nodes[slot];
                const size_t id = slab_index * LITRYN_SOURCE_NODE_SLAB_CAPACITY + slot;
                if (node->references != 0)
                {
                    ++live;
                    if (state.marks[id] != 2 || state.references[id] != node->references)
                    {
                        result = LITRYN_ERROR_INVALID_ARGUMENT;
                        break;
                    }
                }
            }
        }
        if (result == LITRYN_OK && live != source->pool.live_nodes)
        {
            result = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
done:
    litryn_deallocate(litryn_allocator_system(), reference_memory, slots * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(litryn_allocator_system(), mark_memory, slots, 1);
    return result;
}

static size_t tree_height(const litryn_source *source)
{
    size_t height = 0;
    litryn_source_node_id id = source->root;
    while (id != LITRYN_SOURCE_NODE_NONE)
    {
        const litryn_source_node *node = pool_node_const(&source->pool, id);
        ++height;
        if (node->kind == LITRYN_SOURCE_NODE_LEAF)
        {
            break;
        }
        id = node->as.internal[0].node;
    }
    return height;
}

void litryn_source_metrics_reset(litryn_source *source)
{
    if (source != NULL)
    {
#if LITRYN_ENABLE_SOURCE_METRICS
        const size_t pieces = source->root == LITRYN_SOURCE_NODE_NONE
                                  ? 0
                                  : pool_node_const(&source->pool, source->root)->pieces;
#endif
        source->metrics = (litryn_source_metrics){0};
#if LITRYN_ENABLE_SOURCE_METRICS
        source->metrics.peak_piece_count = pieces;
#endif
    }
}

litryn_source_measurement litryn_source_measure(const litryn_source *source)
{
    litryn_source_measurement result = {0};
    if (source != NULL)
    {
        result.activity = source->metrics;
        result.piece_count = litryn_source_tree_piece_count(source);
        result.tree_height = tree_height(source);
        result.live_node_slots = source->pool.live_nodes;
        result.slab_count = source->pool.slabs.length;
        result.slab_capacity = source->pool.slabs.length * LITRYN_SOURCE_NODE_SLAB_CAPACITY;
        result.free_node_slots = result.slab_capacity - result.live_node_slots;
        result.tree_metadata_bytes =
            source->pool.slabs.length * sizeof(litryn_source_node_slab) +
            source->pool.slabs.capacity * sizeof(litryn_source_node_slab *);
        result.dense_piece_bytes = result.piece_count * sizeof(litryn_source_piece);
        result.base_bytes = source->base_length;
        result.add_bytes = source->added.length;
        result.add_capacity = source->added.capacity;
        for (size_t slab_index = 0; slab_index < source->pool.slabs.length; ++slab_index)
        {
            const litryn_source_node_slab *slab = pool_slab(&source->pool, slab_index);
            for (size_t slot = 0; slot < slab->used; ++slot)
            {
                const litryn_source_node *node = &slab->nodes[slot];
                if (node->references == 0)
                {
                    continue;
                }
                if (node->kind == LITRYN_SOURCE_NODE_LEAF)
                {
                    ++result.leaf_nodes;
                    for (size_t i = 0; i < node->count; ++i)
                    {
                        if (node->as.leaf[i].added)
                        {
                            result.add_live_bytes += node->as.leaf[i].length;
                        }
                        else
                        {
                            result.base_live_bytes += node->as.leaf[i].length;
                        }
                    }
                }
                else
                {
                    ++result.internal_nodes;
                }
            }
        }
        result.add_dead_bytes = result.add_bytes - result.add_live_bytes;
    }
    return result;
}
