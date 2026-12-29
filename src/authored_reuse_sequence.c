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

size_t litryn_reuse_sequence_bytes(const reuse_rope *rope)
{
    return sizeof(*rope) + (rope->leaf ? rope->item_count * sizeof(rope->items[0]) : 0);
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
    litryn_reuse_sequence_release(rope->left);
    litryn_reuse_sequence_release(rope->right);
    reuse_deallocate(domain, rope, litryn_reuse_sequence_bytes(rope));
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
    status = reuse_allocate(domain, sizeof(*rope) + count * sizeof(*items), (void **)&rope);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *rope = (reuse_rope){.domain = domain,
                         .reference_count = 1,
                         .item_count = count,
                         .node_count = 1,
                         .height = 1,
                         .leaf = true};
    memcpy(rope->items, items, count * sizeof(*items));
    for (size_t i = 0; i < count; ++i)
    {
        size_t item_width;
        rope->items[i].before = width;
        if (!add_size(items[i].gap_before, items[i].extent, &item_width) ||
            !add_size(width, item_width, &width) ||
            (i != 0 && items[i - 1].order_key >= items[i].order_key))
        {
            litryn_reuse_sequence_release(rope);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        rope->above |= items[i].above;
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
    rope->above = left->above | right->above;
    rope->left = left;
    rope->right = right;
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
        if (index < rope->left->item_count)
        {
            rope = rope->left;
        }
        else
        {
            index -= rope->left->item_count;
            if (!add_size(accumulated, rope->left->source_width, &accumulated))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            rope = rope->right;
        }
    }
    if (!add_size(accumulated, rope->items[index].before, &accumulated))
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
        *out = leaf->items[slot];
    }
    return r;
}

size_t litryn_reuse_sequence_count_before(const reuse_rope *rope, size_t position)
{
    size_t count = 0;
    while (rope != NULL && !rope->leaf)
    {
        /* Those on the left start within its width, those on the right at or past it. */
        const bool right = position > rope->left->source_width;
        position -= right ? rope->left->source_width : 0;
        count += right ? rope->left->item_count : 0;
        rope = right ? rope->right : rope->left;
    }
    for (size_t i = 0; rope != NULL && i < rope->item_count &&
                       rope->items[i].before + rope->items[i].gap_before < position;
         ++i)
    {
        ++count;
    }
    return count;
}

litryn_u32 litryn_reuse_sequence_above(const reuse_rope *rope, size_t first, size_t end)
{
    litryn_u32 above = 0;
    const litryn_u32 own = ~REUSE_ITEM_DOCUMENT;
    if (rope == NULL || (rope->above & own) == 0 || first >= end || first >= rope->item_count)
    {
        return 0;
    }
    if (first == 0 && end >= rope->item_count)
    {
        return rope->above & own;
    }
    if (rope->leaf)
    {
        for (size_t i = first; i < end && i < rope->item_count; ++i)
        {
            above |= rope->items[i].above;
        }
        return above & own;
    }
    const size_t left = rope->left->item_count;
    above = litryn_reuse_sequence_above(rope->left, first, end);
    return end <= left ? above
                       : above | litryn_reuse_sequence_above(
                                     rope->right, first < left ? 0 : first - left, end - left);
}

size_t litryn_reuse_sequence_document(const reuse_rope *rope, size_t first)
{
    if (rope == NULL || (rope->above & REUSE_ITEM_DOCUMENT) == 0 || first >= rope->item_count)
    {
        return SIZE_MAX;
    }
    if (rope->leaf)
    {
        size_t i = first;
        while (i < rope->item_count && (rope->items[i].above & REUSE_ITEM_DOCUMENT) == 0)
        {
            ++i;
        }
        return i < rope->item_count ? i : SIZE_MAX;
    }
    const size_t left = rope->left->item_count;
    size_t found = litryn_reuse_sequence_document(rope->left, first);
    if (found == SIZE_MAX)
    {
        found = litryn_reuse_sequence_document(rope->right, first < left ? 0 : first - left);
        found += found == SIZE_MAX ? 0 : left;
    }
    return found;
}

litryn_result litryn_reuse_sequence_cursor_init(const reuse_rope *rope, size_t first,
                                                reuse_rope_cursor *out)
{
    if (out == NULL || (rope != NULL && rope->height >= REUSE_ROPE_CURSOR_CAPACITY))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (reuse_rope_cursor){0};
    if (rope == NULL || first >= rope->item_count)
    {
        return LITRYN_OK;
    }
    while (!rope->leaf)
    {
        const bool right = first >= rope->left->item_count;
        first -= right ? rope->left->item_count : 0;
        if (!right)
        {
            out->pending[out->pending_count++] = rope->right;
        }
        rope = right ? rope->right : rope->left;
    }
    out->leaf = rope;
    out->leaf_index = (litryn_u32)first;
    return LITRYN_OK;
}

litryn_result litryn_reuse_sequence_cursor_next(reuse_rope_cursor *cursor, reuse_rope_item *out)
{
    if (cursor == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (cursor->leaf != NULL && cursor->leaf_index < cursor->leaf->item_count)
    {
        *out = cursor->leaf->items[cursor->leaf_index++];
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
            *out = rope->items[0];
            return LITRYN_OK;
        }
        if (cursor->pending_count > REUSE_ROPE_CURSOR_CAPACITY - 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        cursor->pending[cursor->pending_count++] = rope->right;
        cursor->pending[cursor->pending_count++] = rope->left;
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
    litryn_u32 above = 0;
    if (rope == NULL)
    {
        return true;
    }
    if (rope->leaf)
    {
        if (rope->item_count == 0 || rope->item_count > REUSE_ROPE_LEAF_CAPACITY ||
            rope->height != 1)
        {
            return false;
        }
        items = rope->item_count;
        first = rope->items[0].order_key;
        last = rope->items[items - 1].order_key;
        for (size_t i = 0; i < items; ++i)
        {
            size_t item_width;
            if ((i != 0 && rope->items[i - 1].order_key >= rope->items[i].order_key) ||
                !add_size(rope->items[i].gap_before, rope->items[i].extent, &item_width) ||
                !add_size(width, item_width, &width))
            {
                return false;
            }
            above |= rope->items[i].above;
        }
    }
    else
    {
        const reuse_rope *left = rope->left;
        const reuse_rope *right = rope->right;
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
        above = left->above | right->above;
    }
    return rope->item_count == items && rope->node_count == nodes && rope->source_width == width &&
           rope->first_key == first && rope->last_key == last && rope->above == above;
}

litryn_result litryn_reuse_sequence_find_key(const reuse_rope *rope, litryn_u64 key,
                                             reuse_rope_item *out, size_t *prefix, size_t *index)
{
    size_t accumulated = 0;
    size_t before = 0;
    if (rope == NULL || out == NULL || prefix == NULL || key < rope->first_key ||
        key > rope->last_key)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (!rope->leaf)
    {
        if (key <= rope->left->last_key)
        {
            rope = rope->left;
        }
        else
        {
            if (!add_size(accumulated, rope->left->source_width, &accumulated))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            before += rope->left->item_count;
            rope = rope->right;
        }
    }
    /* Keys rise through the leaf: a binary search, the prefix read from the leaf. */
    size_t low = 0;
    size_t high = rope->item_count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (rope->items[mid].order_key < key)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    if (low == rope->item_count || rope->items[low].order_key != key ||
        !add_size(accumulated, rope->items[low].before, &accumulated))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = rope->items[low];
    *prefix = accumulated;
    if (index != NULL)
    {
        *index = before + low;
    }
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
        const reuse_rope *outer = left->left;
        const reuse_rope *inner = left->right;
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
            status = rope_branch_create((reuse_rope *)outer, inner->left, &first, measurement);
            if (status == LITRYN_OK)
            {
                status =
                    rope_branch_create(inner->right, (reuse_rope *)right, &second, measurement);
            }
            if (status == LITRYN_OK)
            {
                status = rope_branch_create(first, second, out, measurement);
            }
        }
    }
    else
    {
        const reuse_rope *inner = right->left;
        const reuse_rope *outer = right->right;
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
            status = rope_branch_create((reuse_rope *)left, inner->left, &first, measurement);
            if (status == LITRYN_OK)
            {
                status =
                    rope_branch_create(inner->right, (reuse_rope *)outer, &second, measurement);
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
        const reuse_rope *a = left->left;
        const reuse_rope *b = left->right;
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
        const reuse_rope *a = right->left;
        const reuse_rope *b = right->right;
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
        status = rope_leaf_create(rope->domain, rope->items, index, out_left, measurement);
        if (status == LITRYN_OK)
        {
            status = rope_leaf_create(rope->domain, rope->items + index, rope->item_count - index,
                                      out_right, measurement);
        }
        if (status != LITRYN_OK)
        {
            litryn_reuse_sequence_release(*out_left);
            *out_left = NULL;
        }
        return status;
    }
    if (index < rope->left->item_count)
    {
        reuse_rope *a = NULL;
        reuse_rope *b = NULL;
        status = rope_split(rope->left, index, &a, &b, measurement);
        if (status == LITRYN_OK)
        {
            status = rope_join(b, rope->right, out_right, measurement);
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
        status = rope_split(rope->right, index - rope->left->item_count, &a, &b, measurement);
        if (status == LITRYN_OK)
        {
            status = rope_join(rope->left, a, out_left, measurement);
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
