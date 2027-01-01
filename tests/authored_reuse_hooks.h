/* Probes and fault injection into the reuse backend's private structures, for its tests: the
 * pages, records and order keys an edit shares, order keys renumbered to reach key exhaustion, a
 * summary made wrong, and a retain made to fail. */
#ifndef LITRYN_TEST_AUTHORED_REUSE_HOOKS_H
#define LITRYN_TEST_AUTHORED_REUSE_HOOKS_H

#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include "authored_reuse_store.h"
#include "litryn/vector.h"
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
    size_t slot;
    size_t prefix;
    if (rope == NULL || out == NULL || index >= rope->item_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result status = litryn_reuse_sequence_leaf(rope, index, out_leaf, &slot, &prefix);
    if (status == LITRYN_OK)
    {
        *out = (*out_leaf)->items[slot];
    }
    return status;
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
        reuse_group_place place;
        if (litryn_reuse_query_group_base(result->reuse, origin.group, &place) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        key = place.key;
        base = place.base;
    }
    *out_probe = (test_reuse_origin_probe){
        .group = origin.group,
        .placement_key = key,
        .current_group_base = base,
    };
    return LITRYN_OK;
}

/* The document's own children with order keys `stride` apart, their groups placed at them. */
static inline litryn_result test_reuse_rekey(const litryn_authored_result *result,
                                             litryn_u64 stride, litryn_authored_result **out_result)
{
    litryn_authored_result *staged = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    litryn_vector items = {0};
    litryn_vector locators = {0};
    reuse_rope *rope = NULL;
    reuse_pv locator_tree = {0};
    reuse_rope_cursor cursor;
    reuse_rope_item item;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL || out_result == NULL || stride == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_reuse_store_clone(result, &staged, &reuse);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&items, result->allocator, sizeof(reuse_rope_item),
                                    alignof(reuse_rope_item));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&locators, result->allocator, sizeof(litryn_u64),
                                    alignof(litryn_u64));
    }
    for (size_t group = 0; status == LITRYN_OK && group < reuse->locators.count; ++group)
    {
        const litryn_u64 key = pv_get(&reuse->locators, group);
        status = litryn_vector_append(&locators, &key, 1);
    }
    if (status == LITRYN_OK && reuse->root_children != NULL)
    {
        status = litryn_reuse_sequence_cursor_init(reuse->root_children, 0, &cursor);
        while (status == LITRYN_OK && items.length < reuse->root_children->item_count)
        {
            status = litryn_reuse_sequence_cursor_next(&cursor, &item);
            if (status == LITRYN_OK && item.group < locators.length)
            {
                item.order_key = (litryn_u64)(items.length + 1) * stride;
                ((litryn_u64 *)locators.data)[item.group] = item.order_key;
                status = litryn_vector_append(&items, &item, 1);
            }
            else
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_sequence_build(reuse->domain, items.data, items.length, &rope, NULL);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_pv_build(reuse->domain, locators.data, locators.length,
                                             REUSE_PV_VALUES, &locator_tree);
    }
    if (status == LITRYN_OK)
    {
        litryn_reuse_sequence_release(reuse->root_children);
        reuse->root_children = rope;
        rope = NULL;
        litryn_reuse_store_pv_destroy(&reuse->locators);
        reuse->locators = locator_tree;
        *out_result = staged;
        staged = NULL;
    }
    litryn_reuse_sequence_release(rope);
    litryn_vector_destroy(&locators);
    litryn_vector_destroy(&items);
    litryn_authored_result_destroy(staged);
    return status;
}

static inline litryn_result test_reuse_corrupt_summary(const litryn_authored_result *result,
                                                       litryn_authored_result **out_result)
{
    litryn_authored_result *staged = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    reuse_rope *corrupt = NULL;
    size_t bytes;
    litryn_result status;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL || result->reuse->root_children == NULL || out_result == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bytes = litryn_reuse_sequence_bytes(result->reuse->root_children);
    status = litryn_reuse_store_clone(result, &staged, &reuse);
    if (status == LITRYN_OK)
    {
        status = reuse_allocate(reuse->domain, bytes, (void **)&corrupt);
    }
    if (status == LITRYN_OK)
    {
        memcpy(corrupt, reuse->root_children, bytes);
        corrupt->reference_count = 1;
        if (!corrupt->leaf && !litryn_reuse_sequence_retain(corrupt->left))
        {
            reuse_deallocate(reuse->domain, corrupt, bytes);
            corrupt = NULL;
            status = LITRYN_ERROR_LIMIT;
        }
        else if (!corrupt->leaf && !litryn_reuse_sequence_retain(corrupt->right))
        {
            litryn_reuse_sequence_release(corrupt->left);
            reuse_deallocate(reuse->domain, corrupt, bytes);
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
