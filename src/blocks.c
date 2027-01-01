#include "blocks.h"
#include <assert.h>
#include <limits.h>
#include <string.h>

/* What the entries of one stride measure at least and at most, and the flags any of them has: what
 * a search for an entry passes the stride by. */
typedef struct stride_bounds
{
    uint64_t minimum, maximum, flags;
} stride_bounds;

/* A block's bounds and marks follow its payload: mark k holds the sums of its first k * stride
 * entries, so a prefix inside the block measures fewer than `stride` entries past a mark, as a
 * search does past the bounds of the strides holding none it seeks. The stride is the least power
 * of two from LITRYN_BLOCK_MARK_STRIDE that keeps the marks within a seventh of the payload, or the
 * least of all for entries that hold records of their own, beside which the marks are small. */

struct litryn_block
{
    size_t references, count, capacity, allocation_size, entry_size, stride;
    size_t sum[LITRYN_BLOCK_METRICS]; /* Every entry's, for the next mark. */
    stride_bounds *bounds;
    size_t *marks;
    litryn_block_entry_hook let_go; /* Given each entry when the block is reclaimed. */
    max_align_t alignment;
    unsigned char data[];
};

static size_t mark_stride(const litryn_blocks *blocks)
{
    size_t stride = LITRYN_BLOCK_MARK_STRIDE;
    while (!blocks->hold && stride < LITRYN_BLOCK_CAPACITY &&
           blocks->entry_size * stride < sizeof(size_t) * LITRYN_BLOCK_METRICS * 7u)
    {
        stride *= 2;
    }
    return stride;
}

/* An empty block with room for so many entries. */
static litryn_result block_create(const litryn_blocks *blocks, size_t capacity, litryn_block **out)
{
    const size_t align = _Alignof(stride_bounds);
    const size_t stride = mark_stride(blocks);
    const size_t strides = (capacity + stride - 1) / stride;
    const size_t payload = (capacity * blocks->entry_size + align - 1) / align * align;
    const size_t size = sizeof(litryn_block) + payload +
                        strides * (sizeof(stride_bounds) + LITRYN_BLOCK_METRICS * sizeof(size_t));
    litryn_block *block = NULL;
    const litryn_result status =
        litryn_allocate(blocks->allocator, size, _Alignof(litryn_block), (void **)&block);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *block = (litryn_block){.references = 1,
                            .capacity = capacity,
                            .allocation_size = size,
                            .entry_size = blocks->entry_size,
                            .stride = stride,
                            .let_go = blocks->let_go};
    block->bounds = (stride_bounds *)(void *)(block->data + payload);
    block->marks = (size_t *)(void *)(block->bounds + strides);
    *out = block;
    return LITRYN_OK;
}

/* Records the next entry's measure: a mark first when the entry starts a stride. */
static void block_note(litryn_block *block, const litryn_block_metric *metric)
{
    stride_bounds *bounds = &block->bounds[block->count / block->stride];
    if (block->count % block->stride == 0)
    {
        *bounds = (stride_bounds){.minimum = UINT64_MAX};
        memcpy(block->marks + block->count / block->stride * LITRYN_BLOCK_METRICS, block->sum,
               sizeof(block->sum));
    }
    bounds->minimum = metric->minimum < bounds->minimum ? metric->minimum : bounds->minimum;
    bounds->maximum = metric->maximum > bounds->maximum ? metric->maximum : bounds->maximum;
    bounds->flags |= metric->flags;
    for (size_t k = 0; k < LITRYN_BLOCK_METRICS; ++k)
    {
        block->sum[k] += metric->sum[k];
    }
}

/* The next entry, which the block has room for. */
static void block_add(const litryn_blocks *blocks, litryn_block *block, const void *entry,
                      const litryn_block_metric *metric)
{
    void *copy = block->data + block->count * blocks->entry_size;
    memcpy(copy, entry, blocks->entry_size);
    if (blocks->hold)
    {
        blocks->hold(copy);
    }
    block_note(block, metric);
    ++block->count;
}

typedef enum block_index_kind
{
    BLOCK_INDEX_LEAF,
    BLOCK_INDEX_INTERNAL
} block_index_kind;

struct litryn_block_index
{
    size_t references, records, views, leaves, nodes;
    litryn_block_metric total;
    unsigned char height, kind;
};

typedef struct block_index_leaf
{
    litryn_block_index base;
    size_t count;
    litryn_block_view views[]; /* `count` of them: a short sequence has one. */
} block_index_leaf;

static size_t leaf_size(size_t count)
{
    return sizeof(block_index_leaf) + count * sizeof(litryn_block_view);
}

typedef struct block_index_internal
{
    litryn_block_index base;
    litryn_block_index *left, *right;
} block_index_internal;

static litryn_block_metric empty_metric(void)
{
    const litryn_block_metric metric = {
        .sum = {0},
        .minimum = UINT64_MAX,
        .maximum = 0,
        .flags = 0,
    };
    return metric;
}

static void count_work(size_t *value, size_t amount)
{
    *value = amount > SIZE_MAX - *value ? SIZE_MAX : *value + amount;
}

static void add_bounds(litryn_block_metric *to, uint64_t minimum, uint64_t maximum, uint64_t flags)
{
    to->minimum = minimum < to->minimum ? minimum : to->minimum;
    to->maximum = maximum > to->maximum ? maximum : to->maximum;
    to->flags |= flags;
}

static bool add_metric(litryn_block_metric *left, litryn_block_metric right)
{
    for (size_t metric = 0; metric < LITRYN_BLOCK_SUMS; ++metric)
    {
        if (right.sum[metric] > SIZE_MAX - left->sum[metric])
        {
            return false;
        }
    }
    for (size_t metric = 0; metric < LITRYN_BLOCK_METRICS; ++metric)
    {
        left->sum[metric] += right.sum[metric];
    }
    add_bounds(left, right.minimum, right.maximum, right.flags);
    return true;
}

static bool equal_metric(litryn_block_metric left, litryn_block_metric right)
{
    if (left.minimum != right.minimum || left.maximum != right.maximum || left.flags != right.flags)
    {
        return false;
    }
    for (size_t metric = 0; metric < LITRYN_BLOCK_METRICS; ++metric)
    {
        if (left.sum[metric] != right.sum[metric])
        {
            return false;
        }
    }
    return true;
}

static size_t node_height(const litryn_block_index *node)
{
    return node == NULL ? 0 : node->height;
}

static litryn_result check_retain(litryn_blocks *blocks)
{
    if (blocks->fail_retain_countdown == 0)
    {
        return LITRYN_OK;
    }
    if (blocks->fail_retain_countdown == 1)
    {
        blocks->fail_retain_countdown = 0;
        return LITRYN_ERROR_LIMIT;
    }
    --blocks->fail_retain_countdown;
    return LITRYN_OK;
}

static litryn_result block_retain(litryn_blocks *blocks, litryn_block *block)
{
    const litryn_result status = check_retain(blocks);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (block->references == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++block->references;
    count_work(&blocks->work.payload_retains, 1);
    return LITRYN_OK;
}

static void block_release(litryn_allocator allocator, litryn_block *block, litryn_blocks_work *work)
{
    assert(block != NULL && block->references != 0);
    --block->references;
    count_work(&work->payload_releases, 1);
    if (block->references == 0)
    {
        count_work(&work->payload_blocks_reclaimed, 1);
        for (size_t index = 0; block->let_go && index < block->count; ++index)
        {
            block->let_go(block->data + index * block->entry_size);
        }
        litryn_deallocate(allocator, block, block->allocation_size, _Alignof(litryn_block));
    }
}

static litryn_result node_retain(litryn_blocks *blocks, litryn_block_index *node)
{
    if (node == NULL)
    {
        return LITRYN_OK;
    }
    {
        const litryn_result status = check_retain(blocks);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (node->references == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++node->references;
    count_work(&blocks->work.index_retains, 1);
    return LITRYN_OK;
}

static void node_release(litryn_allocator allocator, litryn_block_index *node,
                         litryn_blocks_work *work)
{
    if (node == NULL)
    {
        return;
    }
    assert(node->references != 0);
    --node->references;
    count_work(&work->index_releases, 1);
    if (node->references != 0)
    {
        return;
    }
    count_work(&work->index_nodes_reclaimed, 1);
    if (node->kind == BLOCK_INDEX_LEAF)
    {
        block_index_leaf *leaf = (block_index_leaf *)node;
        for (size_t index = 0; index < leaf->count; ++index)
        {
            block_release(allocator, leaf->views[index].block, work);
        }
        litryn_deallocate(allocator, leaf, leaf_size(leaf->count), _Alignof(block_index_leaf));
    }
    else
    {
        block_index_internal *internal = (block_index_internal *)node;
        node_release(allocator, internal->left, work);
        node_release(allocator, internal->right, work);
        litryn_deallocate(allocator, internal, sizeof(*internal), _Alignof(block_index_internal));
    }
}

static void pending_release(litryn_blocks *blocks)
{
    litryn_block_view *views = blocks->pending.data;
    for (size_t index = 0; index < blocks->pending.length; ++index)
    {
        block_release(blocks->allocator, views[index].block, &blocks->work);
    }
    blocks->pending.length = 0;
}

static void pending_discard_capacity(litryn_blocks *blocks)
{
    litryn_result status;
    litryn_vector_destroy(&blocks->pending);
    status = litryn_vector_init(&blocks->pending, blocks->allocator, sizeof(litryn_block_view),
                                _Alignof(litryn_block_view));
    assert(status == LITRYN_OK);
    (void)status;
}

static litryn_result leaf_create(litryn_blocks *blocks, const litryn_block_view *source,
                                 size_t count, block_index_leaf **out)
{
    block_index_leaf *leaf = NULL;
    litryn_result status;
    if (count == 0 || count > LITRYN_BLOCK_VIEW_LEAF_CAPACITY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_allocate(blocks->allocator, leaf_size(count), _Alignof(block_index_leaf),
                             (void **)&leaf);
    if (status != LITRYN_OK)
    {
        return status;
    }
    memset(leaf, 0, sizeof(*leaf));
    leaf->base.references = 1;
    leaf->base.kind = BLOCK_INDEX_LEAF;
    leaf->base.height = 1;
    leaf->base.total = empty_metric();
    for (size_t index = 0; index < count; ++index)
    {
        litryn_block_view view = source[index];
        if (view.count == 0 || view.first > view.block->count ||
            view.count > view.block->count - view.first)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (view.count > SIZE_MAX - leaf->base.records ||
            !add_metric(&leaf->base.total, view.total))
        {
            status = LITRYN_ERROR_OVERFLOW;
            break;
        }
        status = block_retain(blocks, view.block);
        if (status != LITRYN_OK)
        {
            break;
        }
        leaf->views[leaf->count++] = view;
        leaf->base.records += view.count;
    }
    if (status == LITRYN_OK)
    {
        leaf->base.views = leaf->count;
        leaf->base.leaves = 1;
        leaf->base.nodes = 1;
        count_work(&blocks->work.descriptors_created, leaf->count);
        count_work(&blocks->work.index_nodes_created, 1);
        *out = leaf;
    }
    else
    {
        for (size_t index = 0; index < leaf->count; ++index)
        {
            block_release(blocks->allocator, leaf->views[index].block, &blocks->work);
        }
        litryn_deallocate(blocks->allocator, leaf, leaf_size(count), _Alignof(block_index_leaf));
    }
    return status;
}

static litryn_result internal_create_owned(litryn_blocks *blocks, litryn_block_index *left,
                                           litryn_block_index *right, litryn_block_index **out)
{
    block_index_internal *internal = NULL;
    litryn_result status;
    litryn_block_metric total;
    if (left == NULL || right == NULL ||
        (left->height + 1 < right->height || right->height + 1 < left->height))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (right->records > SIZE_MAX - left->records || right->views > SIZE_MAX - left->views ||
        right->leaves > SIZE_MAX - left->leaves || left->nodes == SIZE_MAX ||
        right->nodes > SIZE_MAX - left->nodes - 1 ||
        (left->height > right->height ? left->height : right->height) == UCHAR_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    total = left->total;
    if (!add_metric(&total, right->total))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status = litryn_allocate(blocks->allocator, sizeof(*internal), _Alignof(block_index_internal),
                             (void **)&internal);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *internal = (block_index_internal){0};
    internal->base.references = 1;
    internal->base.kind = BLOCK_INDEX_INTERNAL;
    internal->base.height =
        (unsigned char)(left->height > right->height ? left->height + 1 : right->height + 1);
    internal->base.records = left->records + right->records;
    internal->base.views = left->views + right->views;
    internal->base.leaves = left->leaves + right->leaves;
    internal->base.nodes = left->nodes + right->nodes + 1;
    internal->base.total = total;
    internal->left = left;
    internal->right = right;
    count_work(&blocks->work.index_nodes_created, 1);
    *out = &internal->base;
    return LITRYN_OK;
}

static litryn_result internal_create_borrowed(litryn_blocks *blocks, litryn_block_index *left,
                                              litryn_block_index *right, litryn_block_index **out)
{
    litryn_result status;
    if (left == NULL || right == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = node_retain(blocks, left);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = node_retain(blocks, right);
    if (status != LITRYN_OK)
    {
        node_release(blocks->allocator, left, &blocks->work);
        return status;
    }
    status = internal_create_owned(blocks, left, right, out);
    if (status != LITRYN_OK)
    {
        node_release(blocks->allocator, right, &blocks->work);
        node_release(blocks->allocator, left, &blocks->work);
    }
    return status;
}

static litryn_result balance_borrowed(litryn_blocks *blocks, litryn_block_index *left,
                                      litryn_block_index *right, litryn_block_index **out)
{
    const size_t left_height = node_height(left);
    const size_t right_height = node_height(right);
    if (left_height <= right_height + 1 && right_height <= left_height + 1)
    {
        return internal_create_borrowed(blocks, left, right, out);
    }
    if (left_height > right_height + 1)
    {
        const block_index_internal *branch = (const block_index_internal *)left;
        if (node_height(branch->left) >= node_height(branch->right))
        {
            litryn_block_index *new_right = NULL;
            litryn_result status =
                internal_create_borrowed(blocks, branch->right, right, &new_right);
            if (status == LITRYN_OK)
            {
                status = internal_create_borrowed(blocks, branch->left, new_right, out);
            }
            node_release(blocks->allocator, new_right, &blocks->work);
            return status;
        }
        else
        {
            const block_index_internal *middle = (const block_index_internal *)branch->right;
            litryn_block_index *new_left = NULL;
            litryn_block_index *new_right = NULL;
            litryn_result status =
                internal_create_borrowed(blocks, branch->left, middle->left, &new_left);
            if (status == LITRYN_OK)
            {
                status = internal_create_borrowed(blocks, middle->right, right, &new_right);
            }
            if (status == LITRYN_OK)
            {
                status = internal_create_borrowed(blocks, new_left, new_right, out);
            }
            node_release(blocks->allocator, new_right, &blocks->work);
            node_release(blocks->allocator, new_left, &blocks->work);
            return status;
        }
    }
    {
        const block_index_internal *branch = (const block_index_internal *)right;
        if (node_height(branch->right) >= node_height(branch->left))
        {
            litryn_block_index *new_left = NULL;
            litryn_result status = internal_create_borrowed(blocks, left, branch->left, &new_left);
            if (status == LITRYN_OK)
            {
                status = internal_create_borrowed(blocks, new_left, branch->right, out);
            }
            node_release(blocks->allocator, new_left, &blocks->work);
            return status;
        }
        else
        {
            const block_index_internal *middle = (const block_index_internal *)branch->left;
            litryn_block_index *new_left = NULL;
            litryn_block_index *new_right = NULL;
            litryn_result status = internal_create_borrowed(blocks, left, middle->left, &new_left);
            if (status == LITRYN_OK)
            {
                status = internal_create_borrowed(blocks, middle->right, branch->right, &new_right);
            }
            if (status == LITRYN_OK)
            {
                status = internal_create_borrowed(blocks, new_left, new_right, out);
            }
            node_release(blocks->allocator, new_right, &blocks->work);
            node_release(blocks->allocator, new_left, &blocks->work);
            return status;
        }
    }
}

static litryn_result join_nodes(litryn_blocks *blocks, litryn_block_index *left,
                                litryn_block_index *right, litryn_block_index **out)
{
    litryn_result status;
    count_work(&blocks->work.index_nodes_visited, 1);
    if (left == NULL || right == NULL)
    {
        litryn_block_index *node = left == NULL ? right : left;
        status = node_retain(blocks, node);
        if (status == LITRYN_OK)
        {
            *out = node;
        }
        return status;
    }
    if (left->kind == BLOCK_INDEX_LEAF && right->kind == BLOCK_INDEX_LEAF &&
        left->views + right->views <= LITRYN_BLOCK_VIEW_LEAF_CAPACITY)
    {
        litryn_block_view views[LITRYN_BLOCK_VIEW_LEAF_CAPACITY];
        const block_index_leaf *a = (const block_index_leaf *)left;
        const block_index_leaf *b = (const block_index_leaf *)right;
        memcpy(views, a->views, a->count * sizeof(views[0]));
        memcpy(views + a->count, b->views, b->count * sizeof(views[0]));
        block_index_leaf *leaf = NULL;
        status = leaf_create(blocks, views, a->count + b->count, &leaf);
        if (status == LITRYN_OK)
        {
            *out = &leaf->base;
        }
        return status;
    }
    if (left->height > right->height + 1)
    {
        const block_index_internal *branch = (const block_index_internal *)left;
        litryn_block_index *joined = NULL;
        status = join_nodes(blocks, branch->right, right, &joined);
        if (status == LITRYN_OK)
        {
            status = balance_borrowed(blocks, branch->left, joined, out);
        }
        node_release(blocks->allocator, joined, &blocks->work);
        return status;
    }
    if (right->height > left->height + 1)
    {
        const block_index_internal *branch = (const block_index_internal *)right;
        litryn_block_index *joined = NULL;
        status = join_nodes(blocks, left, branch->left, &joined);
        if (status == LITRYN_OK)
        {
            status = balance_borrowed(blocks, joined, branch->right, out);
        }
        node_release(blocks->allocator, joined, &blocks->work);
        return status;
    }
    return internal_create_borrowed(blocks, left, right, out);
}

static litryn_result build_views(litryn_blocks *blocks, const litryn_block_view *views,
                                 size_t count, litryn_block_index **out)
{
    if (count <= LITRYN_BLOCK_VIEW_LEAF_CAPACITY)
    {
        block_index_leaf *leaf = NULL;
        const litryn_result status = leaf_create(blocks, views, count, &leaf);
        if (status == LITRYN_OK)
        {
            *out = &leaf->base;
        }
        return status;
    }
    {
        const size_t leaf_count = (count - 1) / LITRYN_BLOCK_VIEW_LEAF_CAPACITY + 1;
        const size_t left_leaves = leaf_count / 2;
        const size_t left_count = left_leaves * LITRYN_BLOCK_VIEW_LEAF_CAPACITY;
        litryn_block_index *left = NULL;
        litryn_block_index *right = NULL;
        litryn_block_index *root = NULL;
        litryn_result status = build_views(blocks, views, left_count, &left);
        if (status == LITRYN_OK)
        {
            status = build_views(blocks, views + left_count, count - left_count, &right);
        }
        if (status == LITRYN_OK)
        {
            status = internal_create_owned(blocks, left, right, &root);
        }
        if (status == LITRYN_OK)
        {
            left = NULL;
            right = NULL;
            *out = root;
        }
        node_release(blocks->allocator, right, &blocks->work);
        node_release(blocks->allocator, left, &blocks->work);
        return status;
    }
}

static litryn_result sliced_view(litryn_blocks *blocks, const litryn_block_view *source,
                                 size_t skip, size_t count, litryn_block_view *out)
{
    litryn_block_view view = *source;
    if (skip > source->count || count == 0 || count > source->count - skip)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    view.first += skip;
    view.count = count;
    if (skip != 0 || count != source->count)
    {
        view.total = empty_metric();
        for (size_t index = 0; index < count; ++index)
        {
            const litryn_block_metric metric =
                blocks->measure(view.block->data + (view.first + index) * blocks->entry_size);
            if (!add_metric(&view.total, metric))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            count_work(&blocks->work.boundary_records_measured, 1);
        }
    }
    *out = view;
    return LITRYN_OK;
}

static litryn_result slice_leaf(litryn_blocks *blocks, const block_index_leaf *leaf, size_t first,
                                size_t count, litryn_block_index **out)
{
    litryn_block_view selected[LITRYN_BLOCK_VIEW_LEAF_CAPACITY];
    const size_t range_start = first;
    const size_t range_end = first + count;
    size_t selected_count = 0;
    size_t base = 0;
    litryn_result status = LITRYN_OK;
    for (size_t index = 0; index < leaf->count && base < range_end; ++index)
    {
        const litryn_block_view *view = &leaf->views[index];
        const size_t end = base + view->count;
        count_work(&blocks->work.descriptors_visited, 1);
        if (range_start < end && base < range_end)
        {
            const size_t start = range_start > base ? range_start : base;
            const size_t stop = range_end < end ? range_end : end;
            const size_t skip = start - base;
            const size_t take = stop - start;
            status = sliced_view(blocks, view, skip, take, &selected[selected_count++]);
            if (status != LITRYN_OK)
            {
                break;
            }
        }
        base = end;
    }
    if (status == LITRYN_OK && selected_count == 0)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        block_index_leaf *copy = NULL;
        status = leaf_create(blocks, selected, selected_count, &copy);
        if (status == LITRYN_OK)
        {
            *out = &copy->base;
        }
    }
    return status;
}

static litryn_result slice_node(litryn_blocks *blocks, litryn_block_index *node, size_t first,
                                size_t count, litryn_block_index **out)
{
    count_work(&blocks->work.index_nodes_visited, 1);
    if (first > node->records || count == 0 || count > node->records - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (first == 0 && count == node->records)
    {
        const litryn_result status = node_retain(blocks, node);
        if (status == LITRYN_OK)
        {
            count_work(&blocks->work.shared_subtrees, 1);
            *out = node;
        }
        return status;
    }
    if (node->kind == BLOCK_INDEX_LEAF)
    {
        return slice_leaf(blocks, (const block_index_leaf *)node, first, count, out);
    }
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        const size_t left_count = internal->left->records;
        if (first + count <= left_count)
        {
            return slice_node(blocks, internal->left, first, count, out);
        }
        if (first >= left_count)
        {
            return slice_node(blocks, internal->right, first - left_count, count, out);
        }
        {
            litryn_block_index *left = NULL;
            litryn_block_index *right = NULL;
            litryn_block_index *joined = NULL;
            const size_t left_take = left_count - first;
            litryn_result status = slice_node(blocks, internal->left, first, left_take, &left);
            if (status == LITRYN_OK)
            {
                status = slice_node(blocks, internal->right, 0, count - left_take, &right);
            }
            if (status == LITRYN_OK)
            {
                status = join_nodes(blocks, left, right, &joined);
            }
            if (status == LITRYN_OK)
            {
                *out = joined;
            }
            node_release(blocks->allocator, right, &blocks->work);
            node_release(blocks->allocator, left, &blocks->work);
            return status;
        }
    }
}

static void count_optional(size_t *value, size_t amount)
{
    if (value != NULL)
    {
        count_work(value, amount);
    }
}

/* The leaf of a sequence that holds entry `index`, *within the leaf. */
static const block_index_leaf *leaf_at(const litryn_block_index *node, size_t index, size_t *within,
                                       size_t *views_before, litryn_blocks_work *work)
{
    size_t view_prefix = 0;
    assert(index < node->records);
    while (node->kind == BLOCK_INDEX_INTERNAL)
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
        if (index < internal->left->records)
        {
            node = internal->left;
        }
        else
        {
            index -= internal->left->records;
            view_prefix += internal->left->views;
            node = internal->right;
        }
    }
    count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
    *within = index;
    if (views_before != NULL)
    {
        *views_before = view_prefix;
    }
    return (const block_index_leaf *)node;
}

/* Where two parts of a sequence meet: the views of the leaves there in order, those that wait
 * between them among them. */
enum
{
    SEAM_VIEWS = 2 * (LITRYN_BLOCK_VIEW_LEAF_CAPACITY + 1) + LITRYN_BLOCK_PENDING_VIEWS
};

typedef struct seam
{
    size_t count, made_count;
    litryn_block_view views[SEAM_VIEWS];
    litryn_block *made[SEAM_VIEWS]; /* The blocks made for it, which it holds. */
} seam;

/* Where the leaves at a sequence's end that have two views together begin, and where those from its
 * entry `first` on that have two of [first, end) do end, `end` at most: a cut leaves its view
 * smaller, and with it the view beside it may no longer have neighbours enough. */
static size_t seam_before(const litryn_block_index *node)
{
    size_t kept = node ? node->records : 0;
    for (size_t views = 0; views < 2 && kept;)
    {
        size_t within;
        const block_index_leaf *leaf = leaf_at(node, kept - 1, &within, NULL, NULL);
        views += leaf->count;
        kept -= leaf->base.records;
    }
    return kept;
}

static size_t seam_after(const litryn_block_index *node, size_t first, size_t end)
{
    for (size_t views = 0; views < 2 && first < end;)
    {
        size_t within;
        const block_index_leaf *leaf = leaf_at(node, first, &within, NULL, NULL);
        size_t at = leaf->base.records;
        for (size_t i = leaf->count; i > 0 && at > within; ++views)
        {
            at -= leaf->views[--i].count;
        }
        first += leaf->base.records - within;
    }
    return first < end ? first : end;
}

/* The views of a sequence's entries [first, end) added to the seam. */
static litryn_result seam_take(litryn_blocks *blocks, seam *s, const litryn_block_index *node,
                               size_t first, size_t end)
{
    litryn_result status = LITRYN_OK;
    while (first < end && status == LITRYN_OK)
    {
        size_t skip;
        const block_index_leaf *leaf = leaf_at(node, first, &skip, NULL, NULL);
        for (size_t i = 0; i < leaf->count && first < end && status == LITRYN_OK; ++i)
        {
            const litryn_block_view *view = &leaf->views[i];
            if (skip >= view->count)
            {
                skip -= view->count;
                continue;
            }
            const size_t left = view->count - skip;
            const size_t count = left < end - first ? left : end - first;
            status = sliced_view(blocks, view, skip, count, &s->views[s->count++]);
            first += count;
            skip = 0;
        }
    }
    return status;
}

/* The entries of so many neighbouring views in a block of their size. *out may be one of them. */
static litryn_result seam_copy(litryn_blocks *blocks, seam *s, const litryn_block_view *views,
                               size_t count, litryn_block_view *out)
{
    litryn_block_view view = {.total = empty_metric()};
    for (size_t i = 0; i < count; ++i)
    {
        view.count += views[i].count;
        if (!add_metric(&view.total, views[i].total))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
    }
    const litryn_result status = block_create(blocks, view.count, &view.block);
    if (status != LITRYN_OK)
    {
        return status;
    }
    s->made[s->made_count++] = view.block;
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t k = 0; k < views[i].count; ++k)
        {
            const void *entry =
                views[i].block->data + (views[i].first + k) * views[i].block->entry_size;
            const litryn_block_metric metric = blocks->measure(entry);
            block_add(blocks, view.block, entry, &metric);
        }
    }
    count_work(&blocks->work.payload_records_joined, view.count);
    *out = view;
    return LITRYN_OK;
}

/* The seam's views laid out anew: parts of one block that follow one another are one view, and
 * small neighbours are joined (LITRYN_BLOCK_JOINED). */
static litryn_result seam_join(litryn_blocks *blocks, seam *s)
{
    litryn_block_view *views = s->views;
    size_t count = 0;
    for (size_t i = 0; i < s->count; ++i)
    {
        litryn_block_view *last = count ? &views[count - 1] : NULL;
        if (last && last->block == views[i].block && last->first + last->count == views[i].first)
        {
            if (!add_metric(&last->total, views[i].total))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            last->count += views[i].count;
        }
        else
        {
            views[count++] = views[i];
        }
    }
    size_t laid = 0;
    for (size_t first = 0, end; first < count; first = end)
    {
        size_t entries = views[first].count;
        for (end = first + 1; end < count && entries + views[end].count <= LITRYN_BLOCK_JOINED;
             ++end)
        {
            entries += views[end].count;
        }
        if (end - first > 1 || 2 * entries < views[first].block->capacity)
        {
            const litryn_result status =
                seam_copy(blocks, s, &views[first], end - first, &views[laid]);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        else
        {
            views[laid] = views[first];
        }
        ++laid;
    }
    s->count = laid;
    return LITRYN_OK;
}

/* A sequence's entries [0, kept), whole leaves of it, and `more` after them: its end alone is made
 * again. */
static litryn_result join_after(litryn_blocks *blocks, litryn_block_index *node, size_t kept,
                                litryn_block_index *more, litryn_block_index **out)
{
    if (kept == 0 || kept == node->records)
    {
        return join_nodes(blocks, kept ? node : NULL, more, out);
    }
    const block_index_internal *internal = (const block_index_internal *)node;
    const size_t left_count = internal->left->records;
    if (kept <= left_count)
    {
        return join_after(blocks, internal->left, kept, more, out);
    }
    litryn_block_index *right = NULL;
    litryn_result status = join_after(blocks, internal->right, kept - left_count, more, &right);
    if (status == LITRYN_OK)
    {
        status = join_nodes(blocks, internal->left, right, out);
    }
    node_release(blocks->allocator, right, &blocks->work);
    return status;
}

/* What waits put into the index, and after it entries [first, end) of `node` (NULL for none): the
 * views where they meet, those of whole leaves, are laid out anew (seam_join) and put into leaves
 * of their own. Another sequence's start is taken as it is there. A failure leaves the sequence as
 * it was. */
static litryn_result settle(litryn_blocks *blocks, litryn_block_index *node, size_t first,
                            size_t end)
{
    litryn_block_index *middle = NULL;
    litryn_block_index *joined = NULL;
    litryn_block_index *right = NULL;
    litryn_block_index *all = NULL;
    seam s;
    s.count = s.made_count = 0;
    litryn_result status;
    if (!blocks->root && !blocks->pending.length && !first)
    {
        status = slice_node(blocks, node, 0, end, &all);
    }
    else
    {
        const size_t kept = seam_before(blocks->root);
        const size_t opened = seam_after(node, first, end);
        status =
            seam_take(blocks, &s, blocks->root, kept, blocks->root ? blocks->root->records : 0);
        for (size_t i = 0; i < blocks->pending.length && status == LITRYN_OK; ++i)
        {
            s.views[s.count++] = ((const litryn_block_view *)blocks->pending.data)[i];
        }
        if (status == LITRYN_OK)
        {
            status = seam_take(blocks, &s, node, first, opened);
        }
        if (status == LITRYN_OK)
        {
            status = seam_join(blocks, &s);
        }
        if (status == LITRYN_OK)
        {
            status = build_views(blocks, s.views, s.count, &middle);
        }
        if (status == LITRYN_OK)
        {
            status = join_after(blocks, blocks->root, kept, middle, &joined);
        }
        if (status == LITRYN_OK && opened < end)
        {
            status = slice_node(blocks, node, opened, end - opened, &right);
        }
        if (status == LITRYN_OK)
        {
            status = join_nodes(blocks, joined, right, &all);
        }
    }
    /* A settlement always adds a nonempty slice or pending views.
     * A missing root cannot replace the old one. */
    if (status == LITRYN_OK && !all)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        litryn_block_index *was = blocks->root;
        blocks->root = all;
        all = was;
        if (blocks->pending.length)
        {
            pending_release(blocks);
            pending_discard_capacity(blocks);
        }
        blocks->count = blocks->root->records;
        memcpy(blocks->total, blocks->root->total.sum, sizeof(blocks->total));
        blocks->flags = blocks->root->total.flags;
    }
    node_release(blocks->allocator, all, &blocks->work);
    node_release(blocks->allocator, right, &blocks->work);
    node_release(blocks->allocator, joined, &blocks->work);
    node_release(blocks->allocator, middle, &blocks->work);
    for (size_t i = 0; i < s.made_count; ++i)
    {
        block_release(blocks->allocator, s.made[i], &blocks->work);
    }
    return status;
}

litryn_result litryn_blocks_init(litryn_blocks *blocks, litryn_allocator allocator,
                                 size_t entry_size, litryn_block_measure measure)
{
    return litryn_blocks_init_held(blocks, allocator, entry_size, measure, NULL, NULL);
}

litryn_result litryn_blocks_init_held(litryn_blocks *blocks, litryn_allocator allocator,
                                      size_t entry_size, litryn_block_measure measure,
                                      litryn_block_entry_hook hold, litryn_block_entry_hook let_go)
{
    if (blocks == NULL || !hold != !let_go)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *blocks = (litryn_blocks){0};
    blocks->allocator = allocator;
    blocks->entry_size = entry_size;
    blocks->measure = measure;
    blocks->hold = hold;
    blocks->let_go = let_go;
    if (entry_size == 0 || measure == NULL ||
        entry_size > (SIZE_MAX - sizeof(litryn_block) -
                      sizeof(size_t) * LITRYN_BLOCK_METRICS * (LITRYN_BLOCK_CAPACITY + 1)) /
                         LITRYN_BLOCK_CAPACITY)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    return litryn_vector_init(&blocks->pending, allocator, sizeof(litryn_block_view),
                              _Alignof(litryn_block_view));
}

void litryn_blocks_destroy(litryn_blocks *blocks)
{
    if (blocks == NULL)
    {
        return;
    }
    node_release(blocks->allocator, blocks->root, &blocks->work);
    blocks->root = NULL;
    pending_release(blocks);
    litryn_vector_destroy(&blocks->pending);
    blocks->count = 0;
    memset(blocks->total, 0, sizeof(blocks->total));
    blocks->flags = 0;
}

litryn_result litryn_blocks_finish(litryn_blocks *blocks)
{
    if (blocks == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return blocks->pending.length == 0 ? LITRYN_OK : settle(blocks, NULL, 0, 0);
}

/* The view new entries go into: the last that waits while its block has room, else a new one's. */
static litryn_result open_view(litryn_blocks *blocks, litryn_block_view **out)
{
    if (blocks->pending.length != 0)
    {
        litryn_block_view *last =
            &((litryn_block_view *)blocks->pending.data)[blocks->pending.length - 1];
        if (last->block->count < last->block->capacity)
        {
            *out = last;
            return LITRYN_OK;
        }
    }
    litryn_result status = blocks->pending.length >= (size_t)LITRYN_BLOCK_PENDING_VIEWS
                               ? litryn_blocks_finish(blocks)
                               : LITRYN_OK;
    litryn_block_view view = {.total = empty_metric()};
    if (status == LITRYN_OK)
    {
        status = block_create(blocks, LITRYN_BLOCK_CAPACITY, &view.block);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_vector_append(&blocks->pending, &view, 1);
    if (status != LITRYN_OK)
    {
        litryn_deallocate(blocks->allocator, view.block, view.block->allocation_size,
                          _Alignof(litryn_block));
        return status;
    }
    *out = &((litryn_block_view *)blocks->pending.data)[blocks->pending.length - 1];
    return LITRYN_OK;
}

litryn_result litryn_blocks_append(litryn_blocks *blocks, const void *entry)
{
    if (blocks == NULL || entry == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_block_metric metric = blocks->measure(entry);
    if (blocks->count == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    for (size_t index = 0; index < LITRYN_BLOCK_SUMS; ++index)
    {
        if (metric.sum[index] > SIZE_MAX - blocks->total[index])
        {
            return LITRYN_ERROR_OVERFLOW;
        }
    }
    litryn_block_view *view = NULL;
    const litryn_result status = open_view(blocks, &view);
    if (status != LITRYN_OK)
    {
        return status;
    }
    block_add(blocks, view->block, entry, &metric);
    ++view->count;
    const bool added = add_metric(&view->total, metric);
    assert(added);
    (void)added;
    ++blocks->count;
    for (size_t index = 0; index < LITRYN_BLOCK_METRICS; ++index)
    {
        blocks->total[index] += metric.sum[index];
    }
    blocks->flags |= metric.flags;
    count_work(&blocks->work.payload_records_appended, 1);
    return LITRYN_OK;
}

bool litryn_blocks_can_share(const litryn_blocks *blocks, const litryn_blocks *old)
{
    return blocks != NULL && old != NULL && blocks != old &&
           litryn_allocator_same(blocks->allocator, old->allocator) &&
           blocks->entry_size == old->entry_size && blocks->measure == old->measure &&
           blocks->hold == old->hold && blocks->let_go == old->let_go;
}

litryn_result litryn_blocks_share(litryn_blocks *blocks, const litryn_blocks *old, size_t first,
                                  size_t count)
{
    if (!litryn_blocks_can_share(blocks, old) || old->pending.length != 0 || first > old->count ||
        count > old->count - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return count == 0 ? litryn_blocks_finish(blocks)
                      : settle(blocks, old->root, first, first + count);
}

litryn_result litryn_blocks_init_shared(litryn_blocks *blocks, const litryn_blocks *of)
{
    const litryn_result status = litryn_blocks_init_held(blocks, of->allocator, of->entry_size,
                                                         of->measure, of->hold, of->let_go);
    return status == LITRYN_OK ? litryn_blocks_share(blocks, of, 0, of->count) : status;
}

const void *litryn_blocks_get(const litryn_blocks *blocks, size_t index)
{
    assert(blocks->pending.length == 0);
    return litryn_blocks_get_counted(blocks, index, NULL);
}

const void *litryn_blocks_made(const litryn_blocks *blocks, size_t index)
{
    const litryn_block_view *views = blocks->pending.data;
    size_t first = blocks->count;
    assert(index < blocks->count);
    for (size_t i = blocks->pending.length; i-- > 0;)
    {
        first -= views[i].count;
        if (index >= first)
        {
            return views[i].block->data + (views[i].first + index - first) * blocks->entry_size;
        }
    }
    return litryn_blocks_get_counted(blocks, index, NULL);
}

const void *litryn_blocks_get_counted(const litryn_blocks *blocks, size_t index,
                                      litryn_blocks_work *work)
{
    size_t within;
    const block_index_leaf *leaf = leaf_at(blocks->root, index, &within, NULL, work);
    for (size_t view_index = 0; view_index < leaf->count; ++view_index)
    {
        const litryn_block_view *view = &leaf->views[view_index];
        count_optional(work == NULL ? NULL : &work->query_descriptors, 1);
        if (within < view->count)
        {
            return view->block->data + (view->first + within) * blocks->entry_size;
        }
        within -= view->count;
    }
    assert(false);
    return NULL;
}

/* Adds the measures of a block's entries from..to-1 into sum. */
static void add_measured(const litryn_blocks *blocks, const litryn_block *block, size_t from,
                         size_t to, size_t sum[LITRYN_BLOCK_METRICS], litryn_blocks_work *work)
{
    for (size_t entry = from; entry < to; ++entry)
    {
        const litryn_block_metric metric =
            blocks->measure(block->data + entry * blocks->entry_size);
        count_optional(work == NULL ? NULL : &work->query_records_measured, 1);
        for (size_t k = 0; k < LITRYN_BLOCK_METRICS; ++k)
        {
            sum[k] += metric.sum[k];
        }
    }
}

/* The sums of a block's first `at` entries: the mark at or before it and the entries after it. */
static void block_prefix(const litryn_blocks *blocks, const litryn_block *block, size_t at,
                         size_t sum[LITRYN_BLOCK_METRICS], litryn_blocks_work *work)
{
    const size_t from = at - at % block->stride;
    memcpy(sum, block->marks + from / block->stride * LITRYN_BLOCK_METRICS,
           LITRYN_BLOCK_METRICS * sizeof(sum[0]));
    add_measured(blocks, block, from, at, sum, work);
}

/* Adds the sums of a view's first `index` entries into prefix, from the block's marks when that
 * measures fewer entries than the view's own. */
static void add_view_prefix(const litryn_blocks *blocks, const litryn_block_view *view,
                            size_t index, size_t prefix[LITRYN_BLOCK_METRICS],
                            litryn_blocks_work *work)
{
    const litryn_block *block = view->block;
    const size_t end = view->first + index;
    if (index <= end % block->stride + view->first % block->stride)
    {
        add_measured(blocks, block, view->first, end, prefix, work);
        return;
    }
    {
        size_t to_end[LITRYN_BLOCK_METRICS];
        size_t to_first[LITRYN_BLOCK_METRICS];
        block_prefix(blocks, block, end, to_end, work);
        block_prefix(blocks, block, view->first, to_first, work);
        for (size_t k = 0; k < LITRYN_BLOCK_METRICS; ++k)
        {
            prefix[k] += to_end[k] - to_first[k];
        }
    }
}

void litryn_blocks_prefix(const litryn_blocks *blocks, size_t index,
                          size_t prefix[LITRYN_BLOCK_METRICS])
{
    litryn_blocks_prefix_counted(blocks, index, prefix, NULL);
}

/* View `i` of those not in the index yet: `*first` and `before`, the entries and the totals before
 * the view after it, made those before this one. */
static const litryn_block_view *view_back(const litryn_blocks *blocks, size_t i, size_t *first,
                                          size_t before[LITRYN_BLOCK_METRICS],
                                          litryn_blocks_work *work)
{
    const litryn_block_view *view = &((const litryn_block_view *)blocks->pending.data)[i];
    *first -= view->count;
    for (size_t metric = 0; metric < LITRYN_BLOCK_METRICS; ++metric)
    {
        before[metric] -= view->total.sum[metric];
    }
    count_optional(work == NULL ? NULL : &work->query_descriptors, 1);
    return view;
}

static const litryn_block_view *view_prefix(const litryn_blocks *blocks, size_t index,
                                            size_t *first, size_t prefix[LITRYN_BLOCK_METRICS],
                                            litryn_blocks_work *work)
{
    const size_t at = index;
    const litryn_block_index *node = blocks->root;
    assert(index <= blocks->count);
    memcpy(prefix, blocks->total, sizeof(blocks->total));
    *first = blocks->count;
    if (index == blocks->count)
    {
        return NULL;
    }
    for (size_t i = blocks->pending.length; i-- > 0;)
    {
        const litryn_block_view *view = view_back(blocks, i, first, prefix, work);
        if (index >= *first)
        {
            return view;
        }
    }
    memset(prefix, 0, LITRYN_BLOCK_METRICS * sizeof(prefix[0]));
    while (node->kind == BLOCK_INDEX_INTERNAL)
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
        if (index < internal->left->records)
        {
            node = internal->left;
        }
        else
        {
            index -= internal->left->records;
            for (size_t metric = 0; metric < LITRYN_BLOCK_METRICS; ++metric)
            {
                prefix[metric] += internal->left->total.sum[metric];
            }
            node = internal->right;
        }
    }
    {
        const block_index_leaf *leaf = (const block_index_leaf *)node;
        count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
        for (size_t view_index = 0; view_index < leaf->count; ++view_index)
        {
            const litryn_block_view *view = &leaf->views[view_index];
            count_optional(work == NULL ? NULL : &work->query_descriptors, 1);
            if (index < view->count)
            {
                *first = at - index;
                return view;
            }
            index -= view->count;
            for (size_t metric = 0; metric < LITRYN_BLOCK_METRICS; ++metric)
            {
                prefix[metric] += view->total.sum[metric];
            }
        }
    }
    assert(false);
    return NULL;
}

void litryn_blocks_prefix_counted(const litryn_blocks *blocks, size_t index,
                                  size_t prefix[LITRYN_BLOCK_METRICS], litryn_blocks_work *work)
{
    size_t first;
    const litryn_block_view *view = view_prefix(blocks, index, &first, prefix, work);
    if (view)
    {
        add_view_prefix(blocks, view, index - first, prefix, work);
    }
}

/* The entry of a view holding `unit` of a metric counted from the view's start (less than the
 * view's total): from the last of the block's marks at or before it when the view spans more than
 * two strides, so fewer than a stride of entries is measured on each side. With `prefix`, the sums
 * of the view's entries before it added there. */
static size_t find_in_view(const litryn_blocks *blocks, const litryn_block_view *view,
                           size_t metric_index, size_t unit, size_t prefix[LITRYN_BLOCK_METRICS],
                           litryn_blocks_work *work)
{
    const litryn_block *block = view->block;
    const size_t stride = block->stride;
    size_t at = view->first;
    if (view->count > 2 * stride)
    {
        size_t to_first[LITRYN_BLOCK_METRICS];
        size_t low = view->first / stride + 1;
        size_t high = (view->first + view->count - 1) / stride + 1;
        block_prefix(blocks, block, view->first, to_first, work);
        unit += to_first[metric_index]; /* Now counted from the block's start. */
        /* The last mark in (first, end) at or before the unit, if one is. */
        while (low < high)
        {
            const size_t middle = low + (high - low) / 2;
            if (block->marks[middle * LITRYN_BLOCK_METRICS + metric_index] <= unit)
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
        if (low > view->first / stride + 1)
        {
            const size_t *mark = block->marks + (low - 1) * LITRYN_BLOCK_METRICS;
            at = (low - 1) * stride;
            unit -= mark[metric_index];
            for (size_t k = 0; prefix && k < LITRYN_BLOCK_METRICS; ++k)
            {
                prefix[k] += mark[k] - to_first[k];
            }
        }
        else
        {
            unit -= to_first[metric_index];
        }
    }
    for (;; ++at)
    {
        const litryn_block_metric metric = blocks->measure(block->data + at * blocks->entry_size);
        count_optional(work == NULL ? NULL : &work->query_records_measured, 1);
        if (unit < metric.sum[metric_index])
        {
            return at - view->first;
        }
        unit -= metric.sum[metric_index];
        for (size_t k = 0; prefix && k < LITRYN_BLOCK_METRICS; ++k)
        {
            prefix[k] += metric.sum[k];
        }
    }
}

/* The view holding a unit of a sum below its total, the entries before the view (*first) and the
 * unit counted from its start. With `prefix`, the totals preceding the view. */
static const litryn_block_view *view_of_unit(const litryn_blocks *blocks, size_t metric_index,
                                             size_t *unit, size_t *first,
                                             size_t prefix[LITRYN_BLOCK_METRICS],
                                             litryn_blocks_work *work)
{
    const litryn_block_index *node = blocks->root;
    assert(metric_index < LITRYN_BLOCK_SUMS && *unit < blocks->total[metric_index]);
    if (blocks->pending.length)
    {
        size_t before[LITRYN_BLOCK_METRICS];
        memcpy(before, blocks->total, sizeof(before));
        *first = blocks->count;
        for (size_t i = blocks->pending.length; i-- > 0;)
        {
            const litryn_block_view *view = view_back(blocks, i, first, before, work);
            if (*unit >= before[metric_index])
            {
                *unit -= before[metric_index];
                if (prefix)
                {
                    memcpy(prefix, before, sizeof(before));
                }
                return view;
            }
        }
    }
    *first = 0;
    if (prefix)
    {
        memset(prefix, 0, LITRYN_BLOCK_METRICS * sizeof(prefix[0]));
    }
    while (node->kind == BLOCK_INDEX_INTERNAL)
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
        if (internal->left->total.sum[metric_index] > *unit)
        {
            node = internal->left;
            continue;
        }
        *unit -= internal->left->total.sum[metric_index];
        *first += internal->left->records;
        for (size_t metric = 0; prefix && metric < LITRYN_BLOCK_METRICS; ++metric)
        {
            prefix[metric] += internal->left->total.sum[metric];
        }
        node = internal->right;
    }
    const block_index_leaf *leaf = (const block_index_leaf *)node;
    count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
    for (size_t view_index = 0; view_index < leaf->count; ++view_index)
    {
        const litryn_block_view *view = &leaf->views[view_index];
        count_optional(work == NULL ? NULL : &work->query_descriptors, 1);
        if (view->total.sum[metric_index] > *unit)
        {
            return view;
        }
        *unit -= view->total.sum[metric_index];
        *first += view->count;
        for (size_t metric = 0; prefix && metric < LITRYN_BLOCK_METRICS; ++metric)
        {
            prefix[metric] += view->total.sum[metric];
        }
    }
    assert(false);
    return NULL;
}

size_t litryn_blocks_find(const litryn_blocks *blocks, size_t metric_index, size_t unit)
{
    return litryn_blocks_find_counted(blocks, metric_index, unit, NULL);
}

size_t litryn_blocks_find_counted(const litryn_blocks *blocks, size_t metric_index, size_t unit,
                                  litryn_blocks_work *work)
{
    assert(metric_index < LITRYN_BLOCK_SUMS && unit <= blocks->total[metric_index]);
    if (unit == blocks->total[metric_index])
    {
        return blocks->count;
    }
    size_t first;
    const litryn_block_view *view = view_of_unit(blocks, metric_index, &unit, &first, NULL, work);
    return first + find_in_view(blocks, view, metric_index, unit, NULL, work);
}

/* The place of a view's entry, but for its prefix. */
static void place_in_view(const litryn_blocks *blocks, const litryn_block_view *view, size_t first,
                          size_t within, litryn_blocks_place *out)
{
    out->run = view->block->data + view->first * blocks->entry_size;
    out->first = first;
    out->count = view->count;
    out->index = first + within;
}

void litryn_blocks_place_at(const litryn_blocks *blocks, size_t index, litryn_blocks_place *out)
{
    assert(index < blocks->count);
    size_t first;
    const litryn_block_view *view = view_prefix(blocks, index, &first, out->prefix, NULL);
    add_view_prefix(blocks, view, index - first, out->prefix, NULL);
    place_in_view(blocks, view, first, index - first, out);
}

void litryn_blocks_place_of(const litryn_blocks *blocks, size_t metric_index, size_t unit,
                            litryn_blocks_place *out)
{
    size_t first;
    const litryn_block_view *view =
        view_of_unit(blocks, metric_index, &unit, &first, out->prefix, NULL);
    place_in_view(blocks, view, first,
                  find_in_view(blocks, view, metric_index, unit, out->prefix, NULL), out);
}

void litryn_blocks_place_near(const litryn_blocks *blocks, size_t metric_index, size_t unit,
                              litryn_blocks_place *place)
{
    /* As far as stepping there costs less than the index's depth. */
    enum
    {
        NEAR = 8
    };

    for (unsigned step = 0; place->run != NULL && step < NEAR; ++step)
    {
        const bool on = unit >= place->prefix[metric_index];
        const size_t within = place->index - place->first;
        if (!on && !within)
        {
            break;
        }
        const litryn_block_metric metric = blocks->measure((const unsigned char *)place->run +
                                                           (within - !on) * blocks->entry_size);
        if (on && unit - place->prefix[metric_index] < metric.sum[metric_index])
        {
            return;
        }
        if (on && within + 1 == place->count)
        {
            break;
        }
        for (size_t k = 0; k < LITRYN_BLOCK_METRICS; ++k)
        {
            place->prefix[k] += on ? metric.sum[k] : 0 - metric.sum[k];
        }
        place->index = on ? place->index + 1 : place->index - 1;
    }
    litryn_blocks_place_of(blocks, metric_index, unit, place);
}

/* What an entry is sought by: a measured minimum less than `ceiling`, or a flag of `mask`. */
typedef struct entry_query
{
    uint64_t ceiling, mask;
} entry_query;

static bool meets(const litryn_block_metric *metric, const entry_query *q)
{
    return metric->minimum < q->ceiling || (metric->flags & q->mask);
}

/* Whether an entry of the stride holding entry `at` of a block may meet the query. */
static bool stride_meets(const litryn_block *block, size_t at, const entry_query *q)
{
    const stride_bounds *bounds = &block->bounds[at / block->stride];
    return bounds->minimum < q->ceiling || (bounds->flags & q->mask);
}

/* Whether entry `at` of a block meets it. */
static bool entry_meets(const litryn_blocks *blocks, const litryn_block *block, size_t at,
                        const entry_query *q, litryn_blocks_work *work)
{
    const litryn_block_metric metric = blocks->measure(block->data + at * blocks->entry_size);
    count_optional(work == NULL ? NULL : &work->query_records_measured, 1);
    return meets(&metric, q);
}

/* The last of a view's first `before` entries that meets the query, its place in the view. */
static bool previous_in_view(const litryn_blocks *blocks, const litryn_block_view *view,
                             size_t before, const entry_query *q, size_t *within,
                             litryn_blocks_work *work)
{
    count_optional(work == NULL ? NULL : &work->query_descriptors, 1);
    if (!meets(&view->total, q))
    {
        return false;
    }
    const litryn_block *block = view->block;
    size_t at = view->first + (before < view->count ? before : view->count);
    while (at > view->first)
    {
        const size_t stride = (at - 1) - (at - 1) % block->stride;
        const size_t from = stride > view->first ? stride : view->first;
        for (at = stride_meets(block, stride, q) ? at : from; at > from; --at)
        {
            if (entry_meets(blocks, block, at - 1, q, work))
            {
                *within = at - 1 - view->first;
                return true;
            }
        }
    }
    return false;
}

/* The first of a view's entries from `from` on that meets the query, likewise. */
static bool next_in_view(const litryn_blocks *blocks, const litryn_block_view *view, size_t from,
                         const entry_query *q, size_t *within, litryn_blocks_work *work)
{
    count_optional(work == NULL ? NULL : &work->query_descriptors, 1);
    if (!meets(&view->total, q))
    {
        return false;
    }
    const litryn_block *block = view->block;
    const size_t end = view->first + view->count;
    size_t at = view->first + from;
    while (at < end)
    {
        const size_t stride = at - at % block->stride + block->stride;
        const size_t to = stride < end ? stride : end;
        for (at = stride_meets(block, at, q) ? at : to; at < to; ++at)
        {
            if (entry_meets(blocks, block, at, q, work))
            {
                *within = at - view->first;
                return true;
            }
        }
    }
    return false;
}

static bool previous_in_node(const litryn_blocks *blocks, const litryn_block_index *node,
                             size_t base, size_t before, const entry_query *q, size_t *out,
                             litryn_blocks_work *work)
{
    count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
    if (before == 0 || !meets(&node->total, q))
    {
        return false;
    }
    if (node->kind == BLOCK_INDEX_INTERNAL)
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        const size_t left_count = internal->left->records;
        if (before > left_count && previous_in_node(blocks, internal->right, base + left_count,
                                                    before - left_count, q, out, work))
        {
            return true;
        }
        return previous_in_node(blocks, internal->left, base,
                                before < left_count ? before : left_count, q, out, work);
    }
    const block_index_leaf *leaf = (const block_index_leaf *)node;
    size_t first = node->records;
    for (size_t view_index = leaf->count; view_index-- > 0;)
    {
        const litryn_block_view *view = &leaf->views[view_index];
        size_t within;
        first -= view->count;
        if (first < before && previous_in_view(blocks, view, before - first, q, &within, work))
        {
            *out = base + first + within;
            return true;
        }
    }
    return false;
}

static size_t find_previous(const litryn_blocks *blocks, size_t before, entry_query q,
                            litryn_blocks_work *work)
{
    const litryn_block_view *views = blocks->pending.data;
    size_t first = blocks->count;
    size_t result = SIZE_MAX;
    assert(before <= blocks->count);
    for (size_t i = blocks->pending.length; i-- > 0;)
    {
        size_t within;
        first -= views[i].count;
        if (first < before &&
            previous_in_view(blocks, &views[i], before - first, &q, &within, work))
        {
            return first + within;
        }
    }
    if (blocks->root != NULL)
    {
        (void)previous_in_node(blocks, blocks->root, 0, before < first ? before : first, &q,
                               &result, work);
    }
    return result;
}

/* The last of a view's entries measuring less than `ceiling`, its first at least; *entry: it. */
static size_t rising_in_view(const litryn_blocks *blocks, const litryn_block_view *view,
                             uint64_t ceiling, const void **entry)
{
    const litryn_block *block = view->block;
    size_t less = view->first;
    size_t past = view->first + view->count;
    /* A stride's first entry is its least, and all but the first stride's are the view's. */
    size_t low = less / block->stride;
    size_t high = (past - 1) / block->stride + 1;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (block->bounds[middle].minimum < ceiling)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    less = low * block->stride > less ? low * block->stride : less;
    past = high * block->stride < past ? high * block->stride : past;
    while (past - less > 1)
    {
        const size_t middle = less + (past - less) / 2;
        const litryn_block_metric metric =
            blocks->measure(block->data + middle * blocks->entry_size);
        if (metric.minimum < ceiling)
        {
            less = middle;
        }
        else
        {
            past = middle;
        }
    }
    *entry = block->data + less * blocks->entry_size;
    return less - view->first;
}

size_t litryn_blocks_find_rising(const litryn_blocks *blocks, uint64_t ceiling, const void **entry)
{
    *entry = NULL;
    const litryn_block_view *views = blocks->pending.data;
    size_t first = blocks->count;
    for (size_t i = blocks->pending.length; i-- > 0;)
    {
        first -= views[i].count;
        if (views[i].total.minimum < ceiling)
        {
            return first + rising_in_view(blocks, &views[i], ceiling, entry);
        }
    }
    const litryn_block_index *node = blocks->root;
    if (node == NULL || node->total.minimum >= ceiling)
    {
        return SIZE_MAX;
    }
    first = 0;
    while (node->kind == BLOCK_INDEX_INTERNAL)
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        const bool right = internal->right->total.minimum < ceiling;
        first += right ? internal->left->records : 0;
        node = right ? internal->right : internal->left;
    }
    const block_index_leaf *leaf = (const block_index_leaf *)node;
    first += node->records;
    size_t i = leaf->count;
    do
    {
        first -= leaf->views[--i].count;
    } while (i > 0 && leaf->views[i].total.minimum >= ceiling);
    return first + rising_in_view(blocks, &leaf->views[i], ceiling, entry);
}

size_t litryn_blocks_find_previous_minimum(const litryn_blocks *blocks, size_t before,
                                           uint64_t ceiling)
{
    return litryn_blocks_find_previous_minimum_counted(blocks, before, ceiling, NULL);
}

size_t litryn_blocks_find_previous_minimum_counted(const litryn_blocks *blocks, size_t before,
                                                   uint64_t ceiling, litryn_blocks_work *work)
{
    return find_previous(blocks, before, (entry_query){.ceiling = ceiling}, work);
}

size_t litryn_blocks_find_previous_flagged(const litryn_blocks *blocks, size_t before,
                                           uint64_t mask)
{
    return find_previous(blocks, before, (entry_query){.mask = mask}, NULL);
}

static bool next_in_node(const litryn_blocks *blocks, const litryn_block_index *node, size_t base,
                         size_t from, const entry_query *q, size_t *out, litryn_blocks_work *work)
{
    count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
    if (from >= node->records || !meets(&node->total, q))
    {
        return false;
    }
    if (node->kind == BLOCK_INDEX_INTERNAL)
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        const size_t left_count = internal->left->records;
        if (from < left_count && next_in_node(blocks, internal->left, base, from, q, out, work))
        {
            return true;
        }
        return next_in_node(blocks, internal->right, base + left_count,
                            from > left_count ? from - left_count : 0, q, out, work);
    }
    const block_index_leaf *leaf = (const block_index_leaf *)node;
    size_t first = 0;
    for (size_t view_index = 0; view_index < leaf->count; ++view_index)
    {
        const litryn_block_view *view = &leaf->views[view_index];
        size_t within;
        if (first + view->count > from &&
            next_in_view(blocks, view, from > first ? from - first : 0, q, &within, work))
        {
            *out = base + first + within;
            return true;
        }
        first += view->count;
    }
    return false;
}

/* Into `to`, what the entries [from, end) of a view measure, whole strides by their bounds. */
static void bounds_in_view(const litryn_blocks *blocks, const litryn_block_view *view, size_t from,
                           size_t end, litryn_block_metric *to)
{
    const litryn_block *block = view->block;
    if (!from && end == view->count)
    {
        add_bounds(to, view->total.minimum, view->total.maximum, view->total.flags);
        return;
    }
    for (size_t at = view->first + from; at < view->first + end;)
    {
        const size_t left = view->first + end - at;
        if (at % block->stride == 0 && (left >= block->stride || at + left == block->count))
        {
            const stride_bounds *bounds = &block->bounds[at / block->stride];
            add_bounds(to, bounds->minimum, bounds->maximum, bounds->flags);
            at += left < block->stride ? left : block->stride;
            continue;
        }
        const litryn_block_metric one = blocks->measure(block->data + at * blocks->entry_size);
        add_bounds(to, one.minimum, one.maximum, one.flags);
        ++at;
    }
}

/* The same of the entries [first, end) of `count` views, the first view's numbered from `at`. */
static void bounds_in_views(const litryn_blocks *blocks, const litryn_block_view *views,
                            size_t count, size_t at, size_t first, size_t end,
                            litryn_block_metric *to)
{
    for (size_t i = 0; i < count && at < end; at += views[i++].count)
    {
        const size_t past = at + views[i].count;
        if (past > first)
        {
            bounds_in_view(blocks, &views[i], first > at ? first - at : 0,
                           (end < past ? end : past) - at, to);
        }
    }
}

/* The same of a node, its first entry numbered `at`: as deep as it is high, for only the nodes an
 * end of the range is in are read further. */
static void bounds_in_node(const litryn_blocks *blocks, const litryn_block_index *node, size_t at,
                           size_t first, size_t end, litryn_block_metric *to)
{
    if (at >= end || at + node->records <= first)
    {
        return;
    }
    if (at >= first && at + node->records <= end)
    {
        add_bounds(to, node->total.minimum, node->total.maximum, node->total.flags);
        return;
    }
    if (node->kind == BLOCK_INDEX_LEAF)
    {
        const block_index_leaf *leaf = (const block_index_leaf *)node;
        bounds_in_views(blocks, leaf->views, leaf->count, at, first, end, to);
        return;
    }
    const block_index_internal *internal = (const block_index_internal *)node;
    bounds_in_node(blocks, internal->left, at, first, end, to);
    bounds_in_node(blocks, internal->right, at + internal->left->records, first, end, to);
}

litryn_block_metric litryn_blocks_bounds(const litryn_blocks *blocks, size_t first, size_t count)
{
    litryn_block_metric to = empty_metric();
    assert(first <= blocks->count && count <= blocks->count - first);
    const size_t indexed = blocks->root ? blocks->root->records : 0;
    if (count && blocks->root)
    {
        bounds_in_node(blocks, blocks->root, 0, first, first + count, &to);
    }
    bounds_in_views(blocks, blocks->pending.data, blocks->pending.length, indexed, first,
                    first + count, &to);
    return to;
}

size_t litryn_blocks_find_flagged(const litryn_blocks *blocks, size_t from, uint64_t mask)
{
    size_t result = SIZE_MAX;
    assert(blocks != NULL && blocks->pending.length == 0 && from <= blocks->count);
    if (blocks->root != NULL)
    {
        (void)next_in_node(blocks, blocks->root, 0, from, &(entry_query){.mask = mask}, &result,
                           NULL);
    }
    return result;
}

/* The view of a leaf that holds its entry *index, which becomes the view's. */
static const litryn_block_view *view_in_leaf(const block_index_leaf *leaf, size_t *index)
{
    const litryn_block_view *view = leaf->views;
    for (; *index >= view->count; ++view)
    {
        *index -= view->count;
    }
    return view;
}

size_t litryn_blocks_together(const litryn_blocks *a, size_t i, const litryn_blocks *b, size_t j)
{
    assert(a && b && !a->pending.length && !b->pending.length && i <= a->count && j <= b->count);
    if (i == a->count || j == b->count)
    {
        return 0;
    }
    const litryn_block_index *x = a->root;
    const litryn_block_index *y = b->root;
    /* A node holds fewer entries than the one it hangs from, so going down in the larger of the two
     * meets the first they share. */
    while (x != y || i != j)
    {
        const bool in_x = x->kind == BLOCK_INDEX_INTERNAL &&
                          (y->kind != BLOCK_INDEX_INTERNAL || x->records >= y->records);
        const litryn_block_index **node = in_x ? &x : &y;
        size_t *at = in_x ? &i : &j;
        if ((*node)->kind != BLOCK_INDEX_INTERNAL)
        {
            const litryn_block_view *v = view_in_leaf((const block_index_leaf *)x, &i);
            const litryn_block_view *w = view_in_leaf((const block_index_leaf *)y, &j);
            const size_t of_v = v->count - i;
            const size_t of_w = w->count - j;
            return v->block != w->block || v->first + i != w->first + j ? 0
                   : of_v < of_w                                        ? of_v
                                                                        : of_w;
        }
        const block_index_internal *internal = (const block_index_internal *)*node;
        const bool left = *at < internal->left->records;
        *at -= left ? 0 : internal->left->records;
        *node = left ? internal->left : internal->right;
    }
    return x->records - i;
}

static size_t view_ordinal(const litryn_blocks *blocks, size_t index)
{
    size_t within;
    size_t views_before;
    const block_index_leaf *leaf = leaf_at(blocks->root, index, &within, &views_before, NULL);
    return views_before + (size_t)(view_in_leaf(leaf, &within) - leaf->views);
}

size_t litryn_blocks_range_views(const litryn_blocks *blocks, size_t first, size_t count)
{
    return count == 0 ? 0
                      : view_ordinal(blocks, first + count - 1) - view_ordinal(blocks, first) + 1;
}

size_t litryn_blocks_view_count(const litryn_blocks *blocks)
{
    assert(blocks != NULL && blocks->pending.length == 0);
    return blocks->root == NULL ? 0 : blocks->root->views;
}

static litryn_result litryn_blocks_cursor_begin_counted(const litryn_blocks *blocks, size_t index,
                                                        litryn_blocks_cursor *cursor,
                                                        litryn_blocks_work *work)
{
    const litryn_block_index *node;
    if (blocks == NULL || cursor == NULL || blocks->pending.length != 0 || index > blocks->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *cursor = (litryn_blocks_cursor){0};
    cursor->blocks = blocks;
    cursor->index = index;
    cursor->work = work;
    if (index == blocks->count)
    {
        return LITRYN_OK;
    }
    node = blocks->root;
    while (node->kind == BLOCK_INDEX_INTERNAL)
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
        if (cursor->depth == LITRYN_BLOCK_CURSOR_DEPTH)
        {
            return LITRYN_ERROR_LIMIT;
        }
        cursor->path[cursor->depth++] = node;
        if (index < internal->left->records)
        {
            node = internal->left;
        }
        else
        {
            index -= internal->left->records;
            node = internal->right;
        }
    }
    cursor->leaf = node;
    count_optional(work == NULL ? NULL : &work->query_index_nodes, 1);
    {
        const block_index_leaf *leaf = (const block_index_leaf *)node;
        for (size_t view = 0; view < leaf->count; ++view)
        {
            count_optional(work == NULL ? NULL : &work->query_descriptors, 1);
            if (index < leaf->views[view].count)
            {
                cursor->view = view;
                cursor->offset = index;
                return LITRYN_OK;
            }
            index -= leaf->views[view].count;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_blocks_cursor_begin(const litryn_blocks *blocks, size_t index,
                                         litryn_blocks_cursor *cursor)
{
    return litryn_blocks_cursor_begin_counted(blocks, index, cursor, NULL);
}

const void *litryn_blocks_cursor_get(const litryn_blocks_cursor *cursor)
{
    const block_index_leaf *leaf;
    const litryn_block_view *view;
    if (cursor == NULL || cursor->leaf == NULL || cursor->index >= cursor->blocks->count)
    {
        return NULL;
    }
    leaf = (const block_index_leaf *)cursor->leaf;
    view = &leaf->views[cursor->view];
    return view->block->data + (view->first + cursor->offset) * cursor->blocks->entry_size;
}

const void *litryn_blocks_cursor_span(const litryn_blocks_cursor *cursor, size_t *count)
{
    const void *at = litryn_blocks_cursor_get(cursor);
    *count =
        at ? ((const block_index_leaf *)cursor->leaf)->views[cursor->view].count - cursor->offset
           : 0;
    return at;
}

bool litryn_blocks_cursor_next(litryn_blocks_cursor *cursor)
{
    const block_index_leaf *leaf;
    const litryn_block_index *child;
    if (cursor == NULL || cursor->leaf == NULL || cursor->index + 1 >= cursor->blocks->count)
    {
        if (cursor != NULL && cursor->blocks != NULL)
        {
            cursor->index = cursor->blocks->count;
            cursor->leaf = NULL;
        }
        return false;
    }
    ++cursor->index;
    leaf = (const block_index_leaf *)cursor->leaf;
    if (++cursor->offset < leaf->views[cursor->view].count)
    {
        return true;
    }
    cursor->offset = 0;
    if (++cursor->view < leaf->count)
    {
        count_optional(cursor->work == NULL ? NULL : &cursor->work->query_descriptors, 1);
        return true;
    }
    child = cursor->leaf;
    while (cursor->depth != 0)
    {
        const block_index_internal *parent =
            (const block_index_internal *)cursor->path[cursor->depth - 1];
        count_optional(cursor->work == NULL ? NULL : &cursor->work->query_index_nodes, 1);
        if (parent->left == child)
        {
            const litryn_block_index *node = parent->right;
            while (node->kind == BLOCK_INDEX_INTERNAL)
            {
                const block_index_internal *internal = (const block_index_internal *)node;
                if (cursor->depth == LITRYN_BLOCK_CURSOR_DEPTH)
                {
                    return false;
                }
                cursor->path[cursor->depth++] = node;
                count_optional(cursor->work == NULL ? NULL : &cursor->work->query_index_nodes, 1);
                node = internal->left;
            }
            cursor->leaf = node;
            cursor->view = 0;
            count_optional(cursor->work == NULL ? NULL : &cursor->work->query_index_nodes, 1);
            count_optional(cursor->work == NULL ? NULL : &cursor->work->query_descriptors, 1);
            return true;
        }
        --cursor->depth;
        child = &parent->base;
    }
    cursor->leaf = NULL;
    return false;
}

litryn_result litryn_blocks_copy(litryn_blocks *blocks, const litryn_blocks *old, size_t first,
                                 size_t count)
{
    litryn_blocks_cursor cursor;
    litryn_result status;
    if (blocks == NULL || old == NULL || blocks == old || blocks->entry_size != old->entry_size ||
        blocks->hold != old->hold || old->pending.length != 0 || first > old->count ||
        count > old->count - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count == 0)
    {
        return LITRYN_OK;
    }
    status = litryn_blocks_cursor_begin_counted(old, first, &cursor, &blocks->work);
    for (size_t index = 0; status == LITRYN_OK && index < count; ++index)
    {
        status = litryn_blocks_append(blocks, litryn_blocks_cursor_get(&cursor));
        if (status == LITRYN_OK)
        {
            count_work(&blocks->work.payload_records_copied, 1);
        }
        if (index + 1 < count && !litryn_blocks_cursor_next(&cursor))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return status;
}

/* The entries the blocks of a node's views have room for. */
static size_t node_room(const litryn_block_index *node)
{
    if (node->kind == BLOCK_INDEX_INTERNAL)
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        return node_room(internal->left) + node_room(internal->right);
    }
    const block_index_leaf *leaf = (const block_index_leaf *)node;
    size_t room = 0;
    for (size_t index = 0; index < leaf->count; ++index)
    {
        room += leaf->views[index].block->capacity;
    }
    return room;
}

litryn_result litryn_blocks_index_info_get(const litryn_blocks *blocks,
                                           litryn_blocks_index_info *out)
{
    if (blocks == NULL || out == NULL || blocks->pending.length != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_blocks_index_info){0};
    if (blocks->root != NULL)
    {
        out->records = blocks->root->records;
        out->views = blocks->root->views;
        out->leaves = blocks->root->leaves;
        out->nodes = blocks->root->nodes;
        out->height = blocks->root->height;
        out->room = node_room(blocks->root);
    }
    return LITRYN_OK;
}

static litryn_result check_node(const litryn_blocks *blocks, const litryn_block_index *node,
                                litryn_block_metric *total, size_t *records, size_t *views,
                                size_t *leaves, size_t *nodes, size_t *height,
                                litryn_blocks_work *work)
{
    count_optional(work == NULL ? NULL : &work->validation_index_nodes, 1);
    if (node == NULL || node->references == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (node->kind == BLOCK_INDEX_LEAF)
    {
        const block_index_leaf *leaf = (const block_index_leaf *)node;
        litryn_block_metric measured = empty_metric();
        size_t record_count = 0;
        if (leaf->count == 0 || leaf->count > LITRYN_BLOCK_VIEW_LEAF_CAPACITY || node->height != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t index = 0; index < leaf->count; ++index)
        {
            const litryn_block_view *view = &leaf->views[index];
            litryn_block_metric view_total = empty_metric();
            count_optional(work == NULL ? NULL : &work->validation_descriptors, 1);
            if (view->block == NULL || view->block->references == 0 || view->count == 0 ||
                view->block->count > view->block->capacity || view->first > view->block->count ||
                view->count > view->block->count - view->first)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (size_t entry = 0; entry < view->count; ++entry)
            {
                const size_t at = view->first + entry;
                const stride_bounds *bounds = &view->block->bounds[at / view->block->stride];
                const litryn_block_metric metric =
                    blocks->measure(view->block->data + at * blocks->entry_size);
                count_optional(work == NULL ? NULL : &work->validation_records, 1);
                if (metric.minimum < bounds->minimum || metric.maximum > bounds->maximum ||
                    (metric.flags & ~bounds->flags))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT; /* A search would pass it by. */
                }
                if (!add_metric(&view_total, metric))
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
            }
            if (!equal_metric(view_total, view->total) || view->count > SIZE_MAX - record_count ||
                !add_metric(&measured, view_total))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            record_count += view->count;
        }
        *total = measured;
        *records = record_count;
        *views = leaf->count;
        *leaves = 1;
        *nodes = 1;
        *height = 1;
    }
    else if (node->kind == BLOCK_INDEX_INTERNAL)
    {
        const block_index_internal *internal = (const block_index_internal *)node;
        litryn_block_metric left_total;
        litryn_block_metric right_total;
        size_t left_records;
        size_t right_records;
        size_t left_views;
        size_t right_views;
        size_t left_leaves;
        size_t right_leaves;
        size_t left_nodes;
        size_t right_nodes;
        size_t left_height;
        size_t right_height;
        litryn_result status =
            check_node(blocks, internal->left, &left_total, &left_records, &left_views,
                       &left_leaves, &left_nodes, &left_height, work);
        if (status == LITRYN_OK)
        {
            status = check_node(blocks, internal->right, &right_total, &right_records, &right_views,
                                &right_leaves, &right_nodes, &right_height, work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (left_height > right_height + 1 || right_height > left_height + 1 ||
            right_records > SIZE_MAX - left_records || right_views > SIZE_MAX - left_views ||
            right_leaves > SIZE_MAX - left_leaves || left_nodes == SIZE_MAX ||
            right_nodes > SIZE_MAX - left_nodes - 1 || !add_metric(&left_total, right_total))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *total = left_total;
        *records = left_records + right_records;
        *views = left_views + right_views;
        *leaves = left_leaves + right_leaves;
        *nodes = left_nodes + right_nodes + 1;
        *height = (left_height > right_height ? left_height : right_height) + 1;
    }
    else
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (*records != node->records || *views != node->views || *leaves != node->leaves ||
        *nodes != node->nodes || *height != node->height || !equal_metric(*total, node->total))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

litryn_result litryn_blocks_check(const litryn_blocks *blocks)
{
    return litryn_blocks_check_counted(blocks, NULL);
}

litryn_result litryn_blocks_check_counted(const litryn_blocks *blocks, litryn_blocks_work *work)
{
    litryn_block_metric total;
    size_t records;
    size_t views;
    size_t leaves;
    size_t nodes;
    size_t height;
    litryn_result status;
    if (blocks == NULL || blocks->pending.length != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (blocks->root == NULL)
    {
        const size_t none[LITRYN_BLOCK_METRICS] = {0};
        return blocks->count == 0 && !blocks->flags &&
                       !memcmp(blocks->total, none, sizeof(blocks->total))
                   ? LITRYN_OK
                   : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status =
        check_node(blocks, blocks->root, &total, &records, &views, &leaves, &nodes, &height, work);
    if (status != LITRYN_OK || records != blocks->count || total.flags != blocks->flags ||
        memcmp(total.sum, blocks->total, sizeof(blocks->total)) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static size_t work_delta(size_t after, size_t before)
{
    return after >= before ? after - before : 0;
}

litryn_blocks_work litryn_blocks_work_delta(litryn_blocks_work after, litryn_blocks_work before)
{
    litryn_blocks_work result = {0};
    result.payload_records_appended =
        work_delta(after.payload_records_appended, before.payload_records_appended);
    result.payload_records_copied =
        work_delta(after.payload_records_copied, before.payload_records_copied);
    result.payload_records_joined =
        work_delta(after.payload_records_joined, before.payload_records_joined);
    result.descriptors_visited = work_delta(after.descriptors_visited, before.descriptors_visited);
    result.descriptors_created = work_delta(after.descriptors_created, before.descriptors_created);
    result.boundary_records_measured =
        work_delta(after.boundary_records_measured, before.boundary_records_measured);
    result.index_nodes_visited = work_delta(after.index_nodes_visited, before.index_nodes_visited);
    result.index_nodes_created = work_delta(after.index_nodes_created, before.index_nodes_created);
    result.shared_subtrees = work_delta(after.shared_subtrees, before.shared_subtrees);
    result.index_retains = work_delta(after.index_retains, before.index_retains);
    result.index_releases = work_delta(after.index_releases, before.index_releases);
    result.index_nodes_reclaimed =
        work_delta(after.index_nodes_reclaimed, before.index_nodes_reclaimed);
    result.payload_retains = work_delta(after.payload_retains, before.payload_retains);
    result.payload_releases = work_delta(after.payload_releases, before.payload_releases);
    result.payload_blocks_reclaimed =
        work_delta(after.payload_blocks_reclaimed, before.payload_blocks_reclaimed);
    result.query_index_nodes = work_delta(after.query_index_nodes, before.query_index_nodes);
    result.query_descriptors = work_delta(after.query_descriptors, before.query_descriptors);
    result.query_records_measured =
        work_delta(after.query_records_measured, before.query_records_measured);
    result.validation_index_nodes =
        work_delta(after.validation_index_nodes, before.validation_index_nodes);
    result.validation_descriptors =
        work_delta(after.validation_descriptors, before.validation_descriptors);
    result.validation_records = work_delta(after.validation_records, before.validation_records);
    return result;
}

void litryn_blocks_test_fail_retain(litryn_blocks *blocks, size_t retain_ordinal)
{
    if (blocks != NULL)
    {
        blocks->fail_retain_countdown = retain_ordinal;
    }
}

litryn_result litryn_blocks_test_adjust_root_sum(litryn_blocks *blocks, size_t metric,
                                                 ptrdiff_t delta)
{
    size_t amount;
    if (blocks == NULL || blocks->root == NULL || metric >= LITRYN_BLOCK_METRICS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (delta >= 0)
    {
        amount = (size_t)delta;
        if (amount > SIZE_MAX - blocks->root->total.sum[metric])
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        blocks->root->total.sum[metric] += amount;
    }
    else
    {
        amount = (size_t)(-(delta + 1)) + 1;
        if (amount > blocks->root->total.sum[metric])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        blocks->root->total.sum[metric] -= amount;
    }
    return LITRYN_OK;
}
