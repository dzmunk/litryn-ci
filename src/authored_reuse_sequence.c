#include "authored_reuse_sequence.h"
#include <string.h>

bool litryn_reuse_sequence_retain(reuse_rope *rope)
{
    if (rope == NULL || rope->reference_count == SIZE_MAX || !retain_permitted(rope->domain))
    {
        return false;
    }
    ++rope->reference_count;
    ++rope->domain->retain_calls;
    return true;
}

void litryn_reuse_sequence_release(reuse_rope *rope)
{
    reuse_domain *domain;
    if (rope == NULL)
    {
        return;
    }
    ++rope->domain->ownership_release_calls;
    if (--rope->reference_count != 0)
    {
        return;
    }
    domain = rope->domain;
    if (!rope->leaf)
    {
        litryn_reuse_sequence_release(rope->as.branch.left);
        litryn_reuse_sequence_release(rope->as.branch.right);
    }
    else
    {
        for (litryn_u32 i = 0; i < rope->as.leaf.count; ++i)
        {
            litryn_reuse_sequence_release(rope->as.leaf.items[i].body);
        }
    }
    reuse_deallocate(domain, rope, sizeof(*rope));
}

static litryn_result rope_leaf_create(reuse_domain *domain, const reuse_rope_item *items,
                                      size_t count, reuse_rope **out,
                                      litryn_authored_reuse_measurement *measurement)
{
    reuse_rope *rope = NULL;
    size_t width = 0;
    litryn_result status;
    if (domain == NULL || out == NULL || count == 0 || count > REUSE_ROPE_LEAF_CAPACITY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = reuse_allocate(domain, sizeof(*rope), (void **)&rope);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *rope = (reuse_rope){0};
    rope->domain = domain;
    rope->reference_count = 1;
    rope->item_count = count;
    rope->node_count = 1;
    rope->height = 1;
    rope->leaf = true;
    rope->as.leaf.count = 0;
    memcpy(rope->as.leaf.items, items, count * sizeof(*items));
    /* Each item's body is held by this leaf; until all are, the leaf holds only those before. */
    for (size_t i = 0; i < count; ++i)
    {
        if (items[i].body && !litryn_reuse_sequence_retain(items[i].body))
        {
            for (size_t k = i; k < count; ++k)
            {
                rope->as.leaf.items[k].body = NULL;
            }
            rope->as.leaf.count = (litryn_u32)count;
            litryn_reuse_sequence_release(rope);
            return LITRYN_ERROR_LIMIT;
        }
    }
    rope->as.leaf.count = (litryn_u32)count;
    for (size_t i = 0; i < count; ++i)
    {
        size_t item_width;
        rope->as.leaf.before[i] = width;
        if (!add_size(items[i].gap_before, items[i].extent, &item_width) ||
            !add_size(width, item_width, &width) ||
            (i != 0 && items[i - 1].order_key >= items[i].order_key))
        {
            litryn_reuse_sequence_release(rope);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        rope->has_issues = rope->has_issues || items[i].subtree_issues;
        rope->has_incomplete = rope->has_incomplete || items[i].subtree_incomplete;
    }
    rope->source_width = width;
    rope->first_key = items[0].order_key;
    rope->last_key = items[count - 1].order_key;
    if (measurement != NULL)
    {
        ++measurement->sequence_nodes_created;
        metric_add(&measurement->sequence_items_created, count);
    }
    *out = rope;
    return LITRYN_OK;
}

static litryn_result rope_branch_create(reuse_rope *left, reuse_rope *right, reuse_rope **out,
                                        litryn_authored_reuse_measurement *measurement)
{
    reuse_rope *rope = NULL;
    reuse_domain *domain;
    litryn_result status;
    if (left == NULL || right == NULL || out == NULL || left->domain != right->domain ||
        left->last_key >= right->first_key ||
        !add_size(left->item_count, right->item_count, &(size_t){0}) ||
        !add_size(left->source_width, right->source_width, &(size_t){0}))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    domain = left->domain;
    if (!litryn_reuse_sequence_retain(left))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (!litryn_reuse_sequence_retain(right))
    {
        litryn_reuse_sequence_release(left);
        return LITRYN_ERROR_LIMIT;
    }
    status = reuse_allocate(domain, sizeof(*rope), (void **)&rope);
    if (status != LITRYN_OK)
    {
        litryn_reuse_sequence_release(right);
        litryn_reuse_sequence_release(left);
        return status;
    }
    *rope = (reuse_rope){0};
    rope->domain = domain;
    rope->reference_count = 1;
    rope->item_count = left->item_count + right->item_count;
    rope->node_count = left->node_count + right->node_count + 1;
    rope->source_width = left->source_width + right->source_width;
    rope->first_key = left->first_key;
    rope->last_key = right->last_key;
    rope->height = (left->height > right->height ? left->height : right->height) + 1;
    rope->has_issues = left->has_issues || right->has_issues;
    rope->has_incomplete = left->has_incomplete || right->has_incomplete;
    rope->as.branch.left = left;
    rope->as.branch.right = right;
    if (measurement != NULL)
    {
        ++measurement->sequence_nodes_created;
    }
    *out = rope;
    return LITRYN_OK;
}

litryn_result litryn_reuse_sequence_build(reuse_domain *domain, const reuse_rope_item *items,
                                          size_t count, reuse_rope **out,
                                          litryn_authored_reuse_measurement *measurement)
{
    size_t left_count;
    reuse_rope *left = NULL;
    reuse_rope *right = NULL;
    litryn_result status;
    if (out == NULL || (count != 0 && items == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (count == 0)
    {
        return LITRYN_OK;
    }
    if (count <= REUSE_ROPE_LEAF_CAPACITY)
    {
        return rope_leaf_create(domain, items, count, out, measurement);
    }
    left_count = count / 2;
    status = litryn_reuse_sequence_build(domain, items, left_count, &left, measurement);
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_sequence_build(domain, items + left_count, count - left_count, &right,
                                             measurement);
    }
    if (status == LITRYN_OK)
    {
        status = rope_branch_create(left, right, out, measurement);
    }
    litryn_reuse_sequence_release(right);
    litryn_reuse_sequence_release(left);
    return status;
}

litryn_result litryn_reuse_sequence_leaf(const reuse_rope *rope, size_t index,
                                         const reuse_rope **leaf, size_t *slot, size_t *prefix)
{
    size_t accumulated = 0;
    if (rope == NULL || !leaf || !slot || index >= rope->item_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (!rope->leaf)
    {
        if (index < rope->as.branch.left->item_count)
        {
            rope = rope->as.branch.left;
        }
        else
        {
            index -= rope->as.branch.left->item_count;
            if (!add_size(accumulated, rope->as.branch.left->source_width, &accumulated))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            rope = rope->as.branch.right;
        }
    }
    if (!add_size(accumulated, rope->as.leaf.before[index], &accumulated))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *leaf = rope;
    *slot = index;
    if (prefix != NULL)
    {
        *prefix = accumulated;
    }
    return LITRYN_OK;
}

litryn_result litryn_reuse_sequence_get(const reuse_rope *rope, size_t index, reuse_rope_item *out,
                                        size_t *prefix)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const reuse_rope *leaf;
    size_t slot;
    const litryn_result r = litryn_reuse_sequence_leaf(rope, index, &leaf, &slot, prefix);
    if (r == LITRYN_OK)
    {
        *out = leaf->as.leaf.items[slot];
    }
    return r;
}

size_t litryn_reuse_sequence_count_starting(const reuse_rope *rope, size_t position, bool strict)
{
    size_t count = 0;
    while (rope != NULL && !rope->leaf)
    {
        /* Every item of the left side starts at or before its width, every one of the right at
         * or after it. */
        const reuse_rope *left = rope->as.branch.left;
        if (strict ? position > left->source_width : position >= left->source_width)
        {
            count += left->item_count;
            position -= left->source_width;
            rope = rope->as.branch.right;
        }
        else
        {
            rope = left;
        }
    }
    for (litryn_u32 i = 0; rope != NULL && i < rope->as.leaf.count; ++i)
    {
        count += strict ? rope->as.leaf.before[i] < position : rope->as.leaf.before[i] <= position;
    }
    return count;
}

litryn_result litryn_reuse_sequence_cursor_init(const reuse_rope *rope, reuse_rope_cursor *out)
{
    if (out == NULL || (rope != NULL && rope->height >= REUSE_ROPE_CURSOR_CAPACITY))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (reuse_rope_cursor){0};
    if (rope != NULL)
    {
        out->pending[out->pending_count++] = rope;
    }
    return LITRYN_OK;
}

litryn_result litryn_reuse_sequence_cursor_next(reuse_rope_cursor *cursor, reuse_rope_item *out)
{
    if (cursor == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (cursor->leaf != NULL && cursor->leaf_index < cursor->leaf->as.leaf.count)
    {
        *out = cursor->leaf->as.leaf.items[cursor->leaf_index++];
        return LITRYN_OK;
    }
    cursor->leaf = NULL;
    while (cursor->pending_count != 0)
    {
        const reuse_rope *rope = cursor->pending[--cursor->pending_count];
        if (rope->leaf)
        {
            cursor->leaf = rope;
            cursor->leaf_index = 1;
            *out = rope->as.leaf.items[0];
            return LITRYN_OK;
        }
        if (cursor->pending_count > REUSE_ROPE_CURSOR_CAPACITY - 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        cursor->pending[cursor->pending_count++] = rope->as.branch.right;
        cursor->pending[cursor->pending_count++] = rope->as.branch.left;
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

bool litryn_reuse_sequence_local_summary_valid(const reuse_rope *rope)
{
    size_t items = 0;
    size_t nodes = 1;
    size_t width = 0;
    litryn_u64 first;
    litryn_u64 last;
    bool issues = false;
    bool incomplete = false;
    if (rope == NULL)
    {
        return true;
    }
    if (rope->leaf)
    {
        if (rope->as.leaf.count == 0 || rope->as.leaf.count > REUSE_ROPE_LEAF_CAPACITY ||
            rope->height != 1)
        {
            return false;
        }
        items = rope->as.leaf.count;
        first = rope->as.leaf.items[0].order_key;
        last = rope->as.leaf.items[items - 1].order_key;
        for (size_t i = 0; i < items; ++i)
        {
            size_t item_width;
            if ((i != 0 &&
                 rope->as.leaf.items[i - 1].order_key >= rope->as.leaf.items[i].order_key) ||
                !add_size(rope->as.leaf.items[i].gap_before, rope->as.leaf.items[i].extent,
                          &item_width) ||
                !add_size(width, item_width, &width))
            {
                return false;
            }
            issues = issues || rope->as.leaf.items[i].subtree_issues;
            incomplete = incomplete || rope->as.leaf.items[i].subtree_incomplete;
        }
    }
    else
    {
        const reuse_rope *left = rope->as.branch.left;
        const reuse_rope *right = rope->as.branch.right;
        if (left == NULL || right == NULL || left->domain != rope->domain ||
            right->domain != rope->domain || left->last_key >= right->first_key ||
            left->height > right->height + 1 || right->height > left->height + 1 ||
            !add_size(left->item_count, right->item_count, &items) ||
            !add_size(left->node_count, right->node_count, &nodes) || !add_size(nodes, 1, &nodes) ||
            !add_size(left->source_width, right->source_width, &width) ||
            rope->height != (left->height > right->height ? left->height : right->height) + 1)
        {
            return false;
        }
        first = left->first_key;
        last = right->last_key;
        issues = left->has_issues || right->has_issues;
        incomplete = left->has_incomplete || right->has_incomplete;
    }
    return rope->item_count == items && rope->node_count == nodes && rope->source_width == width &&
           rope->first_key == first && rope->last_key == last && rope->has_issues == issues &&
           rope->has_incomplete == incomplete;
}

litryn_result litryn_reuse_sequence_find_key(const reuse_rope *rope, litryn_u64 key,
                                             reuse_rope_item *out, size_t *prefix)
{
    size_t accumulated = 0;
    if (rope == NULL || out == NULL || prefix == NULL || key < rope->first_key ||
        key > rope->last_key)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (!rope->leaf)
    {
        if (key <= rope->as.branch.left->last_key)
        {
            rope = rope->as.branch.left;
        }
        else
        {
            if (!add_size(accumulated, rope->as.branch.left->source_width, &accumulated))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            rope = rope->as.branch.right;
        }
    }
    /* Keys rise through the leaf: a binary search, the prefix read from the leaf. */
    size_t low = 0;
    size_t high = rope->as.leaf.count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (rope->as.leaf.items[mid].order_key < key)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    if (low == rope->as.leaf.count || rope->as.leaf.items[low].order_key != key ||
        !add_size(accumulated, rope->as.leaf.before[low], &accumulated))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = rope->as.leaf.items[low];
    *prefix = accumulated;
    return LITRYN_OK;
}

static litryn_result rope_join(const reuse_rope *left, const reuse_rope *right, reuse_rope **out,
                               litryn_authored_reuse_measurement *measurement);

static litryn_result rope_rebalance_pair(const reuse_rope *left, const reuse_rope *right,
                                         reuse_rope **out,
                                         litryn_authored_reuse_measurement *measurement)
{
    reuse_rope *first = NULL;
    reuse_rope *second = NULL;
    litryn_result status;
    if (left->height <= right->height + 1 && right->height <= left->height + 1)
    {
        return rope_branch_create((reuse_rope *)left, (reuse_rope *)right, out, measurement);
    }
    if (left->height > right->height + 1)
    {
        const reuse_rope *outer = left->as.branch.left;
        const reuse_rope *inner = left->as.branch.right;
        if (outer->height >= inner->height)
        {
            status =
                rope_branch_create((reuse_rope *)inner, (reuse_rope *)right, &second, measurement);
            if (status == LITRYN_OK)
            {
                status = rope_branch_create((reuse_rope *)outer, second, out, measurement);
            }
        }
        else
        {
            if (inner->leaf)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            status =
                rope_branch_create((reuse_rope *)outer, inner->as.branch.left, &first, measurement);
            if (status == LITRYN_OK)
            {
                status = rope_branch_create(inner->as.branch.right, (reuse_rope *)right, &second,
                                            measurement);
            }
            if (status == LITRYN_OK)
            {
                status = rope_branch_create(first, second, out, measurement);
            }
        }
    }
    else
    {
        const reuse_rope *inner = right->as.branch.left;
        const reuse_rope *outer = right->as.branch.right;
        if (outer->height >= inner->height)
        {
            status =
                rope_branch_create((reuse_rope *)left, (reuse_rope *)inner, &first, measurement);
            if (status == LITRYN_OK)
            {
                status = rope_branch_create(first, (reuse_rope *)outer, out, measurement);
            }
        }
        else
        {
            if (inner->leaf)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            status =
                rope_branch_create((reuse_rope *)left, inner->as.branch.left, &first, measurement);
            if (status == LITRYN_OK)
            {
                status = rope_branch_create(inner->as.branch.right, (reuse_rope *)outer, &second,
                                            measurement);
            }
            if (status == LITRYN_OK)
            {
                status = rope_branch_create(first, second, out, measurement);
            }
        }
    }
    litryn_reuse_sequence_release(second);
    litryn_reuse_sequence_release(first);
    return status;
}

static litryn_result rope_balance(const reuse_rope *left, const reuse_rope *right, reuse_rope **out,
                                  litryn_authored_reuse_measurement *measurement)
{
    litryn_result status;
    if (left->height <= right->height + 1 && right->height <= left->height + 1)
    {
        return rope_branch_create((reuse_rope *)left, (reuse_rope *)right, out, measurement);
    }
    if (left->height > right->height + 1)
    {
        const reuse_rope *a = left->as.branch.left;
        const reuse_rope *b = left->as.branch.right;
        reuse_rope *joined = NULL;
        status = rope_join(b, right, &joined, measurement);
        if (status == LITRYN_OK)
        {
            status = rope_rebalance_pair(a, joined, out, measurement);
        }
        litryn_reuse_sequence_release(joined);
        return status;
    }
    {
        const reuse_rope *a = right->as.branch.left;
        const reuse_rope *b = right->as.branch.right;
        reuse_rope *joined = NULL;
        status = rope_join(left, a, &joined, measurement);
        if (status == LITRYN_OK)
        {
            status = rope_rebalance_pair(joined, b, out, measurement);
        }
        litryn_reuse_sequence_release(joined);
        return status;
    }
}

static litryn_result rope_join(const reuse_rope *left, const reuse_rope *right, reuse_rope **out,
                               litryn_authored_reuse_measurement *measurement)
{
    if (out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (left == NULL)
    {
        if (right != NULL && !litryn_reuse_sequence_retain((reuse_rope *)right))
        {
            return LITRYN_ERROR_LIMIT;
        }
        *out = (reuse_rope *)right;
        return LITRYN_OK;
    }
    if (right == NULL)
    {
        if (!litryn_reuse_sequence_retain((reuse_rope *)left))
        {
            return LITRYN_ERROR_LIMIT;
        }
        *out = (reuse_rope *)left;
        return LITRYN_OK;
    }
    return rope_balance(left, right, out, measurement);
}

static litryn_result rope_split(const reuse_rope *rope, size_t index, reuse_rope **out_left,
                                reuse_rope **out_right,
                                litryn_authored_reuse_measurement *measurement)
{
    litryn_result status;
    if (out_left == NULL || out_right == NULL || (rope != NULL && index > rope->item_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_left = NULL;
    *out_right = NULL;
    if (rope == NULL)
    {
        return index == 0 ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (index == 0)
    {
        if (!litryn_reuse_sequence_retain((reuse_rope *)rope))
        {
            return LITRYN_ERROR_LIMIT;
        }
        *out_right = (reuse_rope *)rope;
        return LITRYN_OK;
    }
    if (index == rope->item_count)
    {
        if (!litryn_reuse_sequence_retain((reuse_rope *)rope))
        {
            return LITRYN_ERROR_LIMIT;
        }
        *out_left = (reuse_rope *)rope;
        return LITRYN_OK;
    }
    if (rope->leaf)
    {
        status = rope_leaf_create(rope->domain, rope->as.leaf.items, index, out_left, measurement);
        if (status == LITRYN_OK)
        {
            status = rope_leaf_create(rope->domain, rope->as.leaf.items + index,
                                      rope->as.leaf.count - index, out_right, measurement);
        }
        if (status != LITRYN_OK)
        {
            litryn_reuse_sequence_release(*out_left);
            *out_left = NULL;
        }
        return status;
    }
    if (index < rope->as.branch.left->item_count)
    {
        reuse_rope *a = NULL;
        reuse_rope *b = NULL;
        status = rope_split(rope->as.branch.left, index, &a, &b, measurement);
        if (status == LITRYN_OK)
        {
            status = rope_join(b, rope->as.branch.right, out_right, measurement);
        }
        if (status == LITRYN_OK)
        {
            *out_left = a;
            a = NULL;
        }
        litryn_reuse_sequence_release(b);
        litryn_reuse_sequence_release(a);
        return status;
    }
    {
        reuse_rope *a = NULL;
        reuse_rope *b = NULL;
        status = rope_split(rope->as.branch.right, index - rope->as.branch.left->item_count, &a, &b,
                            measurement);
        if (status == LITRYN_OK)
        {
            status = rope_join(rope->as.branch.left, a, out_left, measurement);
        }
        if (status == LITRYN_OK)
        {
            *out_right = b;
            b = NULL;
        }
        litryn_reuse_sequence_release(a);
        litryn_reuse_sequence_release(b);
        return status;
    }
}

litryn_result litryn_reuse_sequence_replace(const reuse_rope *old, size_t start,
                                            size_t remove_count, const reuse_rope_item *insert,
                                            size_t insert_count, reuse_rope **out,
                                            litryn_authored_reuse_measurement *measurement)
{
    reuse_rope *prefix = NULL;
    reuse_rope *removed_and_suffix = NULL;
    reuse_rope *removed = NULL;
    reuse_rope *suffix = NULL;
    reuse_rope *middle = NULL;
    reuse_rope *joined = NULL;
    litryn_result status;
    if (out == NULL || old == NULL || start > old->item_count ||
        remove_count > old->item_count - start || (insert_count != 0 && insert == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    status = rope_split(old, start, &prefix, &removed_and_suffix, measurement);
    if (status == LITRYN_OK)
    {
        status = rope_split(removed_and_suffix, remove_count, &removed, &suffix, measurement);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_reuse_sequence_build(old->domain, insert, insert_count, &middle, measurement);
    }
    if (status == LITRYN_OK)
    {
        status = rope_join(prefix, middle, &joined, measurement);
    }
    if (status == LITRYN_OK)
    {
        status = rope_join(joined, suffix, out, measurement);
    }
    litryn_reuse_sequence_release(joined);
    litryn_reuse_sequence_release(middle);
    litryn_reuse_sequence_release(suffix);
    litryn_reuse_sequence_release(removed);
    litryn_reuse_sequence_release(removed_and_suffix);
    litryn_reuse_sequence_release(prefix);
    return status;
}

litryn_result litryn_reuse_sequence_to_array(const reuse_rope *rope, reuse_rope_item *items,
                                             size_t *cursor)
{
    if (cursor == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (rope == NULL)
    {
        return LITRYN_OK;
    }
    if (rope->leaf)
    {
        if (rope->as.leaf.count > SIZE_MAX - *cursor || (rope->as.leaf.count != 0 && items == NULL))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (rope->as.leaf.count != 0)
        {
            memcpy(items + *cursor, rope->as.leaf.items, rope->as.leaf.count * sizeof(*items));
        }
        *cursor += rope->as.leaf.count;
        return LITRYN_OK;
    }
    if (litryn_reuse_sequence_to_array(rope->as.branch.left, items, cursor) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_reuse_sequence_to_array(rope->as.branch.right, items, cursor);
}
