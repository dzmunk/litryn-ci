/* Probes and fault injection into the reuse backend's private structures, for its tests: the
 * pages, records and order keys an edit shares, order keys renumbered to reach key exhaustion, a
 * summary made wrong, and a retain made to fail. */
#ifndef LITRYN_TEST_AUTHORED_REUSE_HOOKS_H
#define LITRYN_TEST_AUTHORED_REUSE_HOOKS_H

#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include "authored_reuse_store.h"
#include <stdint.h>
#include <string.h>

typedef struct test_reuse_probe
{
    litryn_u64 semantic_page_identity;
    litryn_u64 semantic_record_identity;
    litryn_u64 origin_group_identity;
    litryn_u64 sequence_leaf_identity;
    litryn_u64 placement_key;
} test_reuse_probe;

typedef struct test_reuse_origin_probe
{
    litryn_u32 group;
    litryn_u64 placement_key;
    size_t current_group_base;
} test_reuse_origin_probe;

/* The item at index and the leaf holding it. */
static inline litryn_result test_reuse_leaf_item(const reuse_rope *rope, size_t index,
                                                 reuse_rope_item *out, const reuse_rope **out_leaf)
{
    if (rope == NULL || out == NULL || index >= rope->item_count)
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
            rope = rope->as.branch.right;
        }
    }
    *out = rope->as.leaf.items[index];
    if (out_leaf != NULL)
    {
        *out_leaf = rope;
    }
    return LITRYN_OK;
}

static inline litryn_result test_reuse_probe_root_child(const litryn_authored_result *result,
                                                        size_t index, test_reuse_probe *out_probe)
{
    reuse_rope_item item;
    const reuse_rope *leaf = NULL;
    reuse_view *view;
    reuse_node *node;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL || out_probe == NULL ||
        test_reuse_leaf_item(result->reuse->root_children, index, &item, &leaf) != LITRYN_OK ||
        litryn_reuse_query_lookup_node_ref(result->reuse, item.child, &view, &node) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)node;
    *out_probe = (test_reuse_probe){
        .semantic_page_identity = (litryn_u64)(uintptr_t)view->page,
        .semantic_record_identity = item.child,
        .origin_group_identity = item.group,
        .sequence_leaf_identity = (litryn_u64)(uintptr_t)leaf,
        .placement_key = item.order_key,
    };
    return LITRYN_OK;
}

static inline litryn_result test_reuse_probe_node(const litryn_authored_result *result,
                                                  litryn_authored_handle handle,
                                                  test_reuse_probe *out_probe)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ref;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL || out_probe == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, handle, &ref, &view, &node) !=
            LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)node;
    *out_probe = (test_reuse_probe){
        .semantic_page_identity = (litryn_u64)(uintptr_t)view->page,
        .semantic_record_identity = ref,
        .origin_group_identity = 0,
        .sequence_leaf_identity = 0,
        .placement_key = 0,
    };
    return LITRYN_OK;
}

static inline litryn_result test_reuse_probe_origin(const litryn_authored_result *result,
                                                    litryn_authored_handle owner, size_t index,
                                                    test_reuse_origin_probe *out_probe)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    reuse_origin origin;
    litryn_u64 key = 0;
    size_t base = 0;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL || out_probe == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, owner, &ignored, &view, &node) !=
            LITRYN_OK ||
        index >= node->origins.count || node->origins.start + index >= view->page->origin_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    origin = page_origins(view->page)[node->origins.start + index];
    if (origin.group != 0)
    {
        reuse_rope_item item;
        if (litryn_reuse_query_group_base(result->reuse, origin.group, &key, &item, &base) !=
            LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    *out_probe = (test_reuse_origin_probe){
        .group = origin.group,
        .placement_key = key,
        .current_group_base = base,
    };
    return LITRYN_OK;
}

static inline litryn_result test_reuse_rekey(const litryn_authored_result *result,
                                             litryn_u64 stride, litryn_authored_result **out_result)
{
    litryn_authored_result *staged = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    reuse_rope_item *items = NULL;
    litryn_u64 *locators = NULL;
    litryn_u64 *parents = NULL;
    reuse_rope *rope = NULL;
    reuse_pv locator_tree = {0};
    reuse_pv parent_tree = {0};
    size_t item_count;
    size_t item_bytes;
    size_t locator_bytes;
    size_t cursor = 0;
    litryn_result status;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL || out_result == NULL || stride == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    item_count =
        result->reuse->root_children == NULL ? 0 : result->reuse->root_children->item_count;
    if ((item_count != 0 && item_count > UINT64_MAX / stride) ||
        !multiply_size(item_count, sizeof(*items), &item_bytes) ||
        !multiply_size(result->reuse->locators.count, sizeof(*locators), &locator_bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status = litryn_reuse_store_clone(result, &staged, &reuse);
    if (status == LITRYN_OK && item_bytes != 0)
    {
        status = litryn_allocate(reuse->domain->allocator, item_bytes, alignof(reuse_rope_item),
                                 (void **)&items);
    }
    if (status == LITRYN_OK && locator_bytes != 0)
    {
        status = litryn_allocate(reuse->domain->allocator, locator_bytes, alignof(litryn_u64),
                                 (void **)&locators);
    }
    if (status == LITRYN_OK && locator_bytes != 0)
    {
        status = litryn_allocate(reuse->domain->allocator, locator_bytes, alignof(litryn_u64),
                                 (void **)&parents);
    }
    if (status == LITRYN_OK &&
        ((item_bytes != 0 && items == NULL) || (locator_bytes != 0 && locators == NULL)))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        if (locator_bytes != 0)
        {
            memset(locators, 0, locator_bytes);
            memset(parents, 0, locator_bytes);
        }
        status = litryn_reuse_sequence_to_array(reuse->root_children, items, &cursor);
    }
    for (size_t i = 0; status == LITRYN_OK && i < cursor; ++i)
    {
        if (items == NULL || locators == NULL)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        items[i].order_key = (litryn_u64)(i + 1) * stride;
        if (items[i].group_count == 0 || items[i].group > UINT32_MAX - (items[i].group_count - 1) ||
            (size_t)items[i].group + items[i].group_count > reuse->locators.count)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        for (litryn_u32 group_offset = 0; group_offset < items[i].group_count; ++group_offset)
        {
            locators[items[i].group + group_offset] = items[i].order_key;
        }
        reuse_rope_cursor nested_cursor;
        reuse_rope_item nested;
        if (items[i].body &&
            litryn_reuse_sequence_cursor_init(items[i].body, &nested_cursor) == LITRYN_OK)
        {
            while (status == LITRYN_OK &&
                   litryn_reuse_sequence_cursor_next(&nested_cursor, &nested) == LITRYN_OK)
            {
                if ((size_t)nested.group + nested.group_count > reuse->locators.count)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                for (litryn_u32 g = 0; g < nested.group_count; ++g)
                {
                    locators[nested.group + g] = nested.order_key;
                    parents[nested.group + g] = items[i].order_key;
                }
            }
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_sequence_build(reuse->domain, items, item_count, &rope, NULL);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_pv_build(reuse->domain, locators, reuse->locators.count,
                                             REUSE_PV_VALUES, &locator_tree);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_pv_build(reuse->domain, parents, reuse->locators.count,
                                             REUSE_PV_VALUES, &parent_tree);
    }
    if (status == LITRYN_OK)
    {
        litryn_reuse_sequence_release(reuse->root_children);
        reuse->root_children = rope;
        rope = NULL;
        litryn_reuse_store_replace_pv(&reuse->locators, locator_tree);
        locator_tree = (reuse_pv){0};
        litryn_reuse_store_replace_pv(&reuse->parents, parent_tree);
        parent_tree = (reuse_pv){0};
        *out_result = staged;
        staged = NULL;
    }
    litryn_reuse_store_pv_destroy(&locator_tree);
    litryn_reuse_store_pv_destroy(&parent_tree);
    litryn_reuse_sequence_release(rope);
    litryn_deallocate(reuse == NULL ? result->allocator : reuse->domain->allocator, locators,
                      locator_bytes, alignof(litryn_u64));
    litryn_deallocate(reuse == NULL ? result->allocator : reuse->domain->allocator, parents,
                      locator_bytes, alignof(litryn_u64));
    litryn_deallocate(reuse == NULL ? result->allocator : reuse->domain->allocator, items,
                      item_bytes, alignof(reuse_rope_item));
    litryn_authored_result_destroy(staged);
    return status;
}

static inline litryn_result test_reuse_corrupt_summary(const litryn_authored_result *result,
                                                       litryn_authored_result **out_result)
{
    litryn_authored_result *staged = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    reuse_rope *corrupt = NULL;
    litryn_result status;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL || result->reuse->root_children == NULL || out_result == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_reuse_store_clone(result, &staged, &reuse);
    if (status == LITRYN_OK)
    {
        status = reuse_allocate(reuse->domain, sizeof(*corrupt), (void **)&corrupt);
    }
    if (status == LITRYN_OK)
    {
        memcpy(corrupt, reuse->root_children, sizeof(*corrupt));
        corrupt->reference_count = 1;
        if (!corrupt->leaf && !litryn_reuse_sequence_retain(corrupt->as.branch.left))
        {
            reuse_deallocate(reuse->domain, corrupt, sizeof(*corrupt));
            corrupt = NULL;
            status = LITRYN_ERROR_LIMIT;
        }
        else if (!corrupt->leaf && !litryn_reuse_sequence_retain(corrupt->as.branch.right))
        {
            litryn_reuse_sequence_release(corrupt->as.branch.left);
            reuse_deallocate(reuse->domain, corrupt, sizeof(*corrupt));
            corrupt = NULL;
            status = LITRYN_ERROR_LIMIT;
        }
    }
    if (status == LITRYN_OK)
    {
        if (corrupt->source_width == SIZE_MAX)
        {
            status = LITRYN_ERROR_OVERFLOW;
        }
        else
        {
            ++corrupt->source_width;
            litryn_reuse_sequence_release(reuse->root_children);
            reuse->root_children = corrupt;
            corrupt = NULL;
            *out_result = staged;
            staged = NULL;
        }
    }
    litryn_reuse_sequence_release(corrupt);
    litryn_authored_result_destroy(staged);
    return status;
}

static inline litryn_result test_reuse_fail_retain(const litryn_authored_result *result,
                                                   size_t retain_ordinal)
{
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result->reuse->domain->fail_retain_countdown = retain_ordinal;
    return LITRYN_OK;
}

#endif
