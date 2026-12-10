#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include "authored_reuse_store.h"
#include <stdlib.h>
#include <string.h>

static bool origin_equal(litryn_authored_origin left, litryn_authored_origin right)
{
    return left.source_entry == right.source_entry && left.start == right.start &&
           left.length == right.length && left.role == right.role &&
           left.occurrence == right.occurrence;
}

static bool generic_name_equal(const litryn_authored_result *left, litryn_authored_name left_name,
                               const litryn_authored_result *right, litryn_authored_name right_name)
{
    size_t left_count;
    size_t right_count;
    if (litryn_authored_result_name_segment_count(left, left_name, &left_count) != LITRYN_OK ||
        litryn_authored_result_name_segment_count(right, right_name, &right_count) != LITRYN_OK ||
        left_count != right_count)
    {
        return false;
    }
    for (size_t i = 0; i < left_count; ++i)
    {
        litryn_authored_origin a;
        litryn_authored_origin b;
        if (litryn_authored_result_name_segment(left, left_name, i, &a) != LITRYN_OK ||
            litryn_authored_result_name_segment(right, right_name, i, &b) != LITRYN_OK ||
            !origin_equal(a, b))
        {
            return false;
        }
    }
    return true;
}

static bool generic_node_payload_equal(const litryn_authored_result *left,
                                       litryn_authored_handle left_handle,
                                       litryn_authored_kind kind,
                                       const litryn_authored_result *right,
                                       litryn_authored_handle right_handle)
{
    switch (litryn_authored_payload_family_for_kind(kind))
    {
        case LITRYN_AUTHORED_PAYLOAD_NONE:
            return true;
        case LITRYN_AUTHORED_PAYLOAD_DOCUMENT:
        {
            litryn_authored_configuration_info a;
            litryn_authored_configuration_info b;
            return litryn_authored_result_configuration(left, left_handle, &a) == LITRYN_OK &&
                   litryn_authored_result_configuration(right, right_handle, &b) == LITRYN_OK &&
                   a.declaration_count == b.declaration_count &&
                   a.structurally_valid == b.structurally_valid;
        }
        case LITRYN_AUTHORED_PAYLOAD_TEXT:
        case LITRYN_AUTHORED_PAYLOAD_STRING:
        {
            const bool string = kind == LITRYN_AUTHORED_STRING_LITERAL;
            size_t ac;
            size_t bc;
            if ((string ? litryn_authored_result_string_fragment_count(left, left_handle, &ac)
                        : litryn_authored_result_text_fragment_count(left, left_handle, &ac)) !=
                    LITRYN_OK ||
                (string ? litryn_authored_result_string_fragment_count(right, right_handle, &bc)
                        : litryn_authored_result_text_fragment_count(right, right_handle, &bc)) !=
                    LITRYN_OK ||
                ac != bc)
            {
                return false;
            }
            for (size_t i = 0; i < ac; ++i)
            {
                if (string)
                {
                    litryn_authored_string_fragment a;
                    litryn_authored_string_fragment b;
                    if (litryn_authored_result_string_fragment(left, left_handle, i, &a) !=
                            LITRYN_OK ||
                        litryn_authored_result_string_fragment(right, right_handle, i, &b) !=
                            LITRYN_OK ||
                        a.kind != b.kind || a.value != b.value ||
                        a.has_secondary_origin != b.has_secondary_origin ||
                        !origin_equal(a.origin, b.origin) ||
                        (a.has_secondary_origin &&
                         !origin_equal(a.secondary_origin, b.secondary_origin)))
                    {
                        return false;
                    }
                }
                else
                {
                    litryn_authored_text_fragment a;
                    litryn_authored_text_fragment b;
                    if (litryn_authored_result_text_fragment(left, left_handle, i, &a) !=
                            LITRYN_OK ||
                        litryn_authored_result_text_fragment(right, right_handle, i, &b) !=
                            LITRYN_OK ||
                        a.kind != b.kind || a.value != b.value ||
                        a.has_secondary_origin != b.has_secondary_origin ||
                        !origin_equal(a.origin, b.origin) ||
                        (a.has_secondary_origin &&
                         !origin_equal(a.secondary_origin, b.secondary_origin)))
                    {
                        return false;
                    }
                }
            }
            return true;
        }
        case LITRYN_AUTHORED_PAYLOAD_LUA:
        {
            litryn_authored_lua_info a;
            litryn_authored_lua_info b;
            return litryn_authored_result_lua(left, left_handle, &a) == LITRYN_OK &&
                   litryn_authored_result_lua(right, right_handle, &b) == LITRYN_OK &&
                   a.complete == b.complete;
        }
        case LITRYN_AUTHORED_PAYLOAD_CONSTRUCT:
        {
            litryn_authored_construct_info a;
            litryn_authored_construct_info b;
            return litryn_authored_result_construct(left, left_handle, &a) == LITRYN_OK &&
                   litryn_authored_result_construct(right, right_handle, &b) == LITRYN_OK &&
                   a.core_form == b.core_form && a.complete == b.complete &&
                   a.has_name == b.has_name &&
                   (!a.has_name || generic_name_equal(left, a.name, right, b.name));
        }
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
        {
            litryn_authored_name a;
            litryn_authored_name b;
            return litryn_authored_result_name(left, left_handle, &a) == LITRYN_OK &&
                   litryn_authored_result_name(right, right_handle, &b) == LITRYN_OK &&
                   generic_name_equal(left, a, right, b);
        }
        case LITRYN_AUTHORED_PAYLOAD_NUMBER:
        {
            litryn_authored_number_info a;
            litryn_authored_number_info b;
            return litryn_authored_result_number(left, left_handle, &a) == LITRYN_OK &&
                   litryn_authored_result_number(right, right_handle, &b) == LITRYN_OK &&
                   a.category == b.category && a.has_sign == b.has_sign &&
                   a.has_fraction == b.has_fraction && a.has_unit == b.has_unit &&
                   a.has_percentage == b.has_percentage;
        }
        case LITRYN_AUTHORED_PAYLOAD_SCALAR:
        {
            litryn_u32 a;
            litryn_u32 b;
            return litryn_authored_result_scalar(left, left_handle, &a) == LITRYN_OK &&
                   litryn_authored_result_scalar(right, right_handle, &b) == LITRYN_OK && a == b;
        }
        case LITRYN_AUTHORED_PAYLOAD_EXPRESSION:
        {
            litryn_authored_operator a;
            litryn_authored_operator b;
            return litryn_authored_result_operator(left, left_handle, &a) == LITRYN_OK &&
                   litryn_authored_result_operator(right, right_handle, &b) == LITRYN_OK && a == b;
        }
        case LITRYN_AUTHORED_PAYLOAD_MISSING:
        {
            litryn_authored_missing_kind ak;
            litryn_authored_missing_kind bk;
            bool ah, bh;
            unsigned char ab;
            unsigned char bb;
            return litryn_authored_result_missing(left, left_handle, &ak, &ah, &ab) == LITRYN_OK &&
                   litryn_authored_result_missing(right, right_handle, &bk, &bh, &bb) ==
                       LITRYN_OK &&
                   ak == bk && ah == bh && ab == bb;
        }
        case LITRYN_AUTHORED_PAYLOAD_INVALID:
        {
            litryn_authored_invalid_kind a;
            litryn_authored_invalid_kind b;
            return litryn_authored_result_invalid(left, left_handle, &a) == LITRYN_OK &&
                   litryn_authored_result_invalid(right, right_handle, &b) == LITRYN_OK && a == b;
        }
        default:
            return false;
    }
}

static bool generic_node_metadata_equal(const litryn_authored_result *left,
                                        litryn_authored_handle left_handle,
                                        const litryn_authored_result *right,
                                        litryn_authored_handle right_handle)
{
    litryn_authored_node_info a;
    litryn_authored_node_info b;
    if (litryn_authored_result_node(left, left_handle, &a) != LITRYN_OK ||
        litryn_authored_result_node(right, right_handle, &b) != LITRYN_OK || a.kind != b.kind ||
        a.flags != b.flags || a.child_count != b.child_count || a.entry_count != b.entry_count ||
        a.reference_count != b.reference_count || a.origin_count != b.origin_count ||
        a.issue_count != b.issue_count ||
        !generic_node_payload_equal(left, left_handle, a.kind, right, right_handle))
    {
        return false;
    }
    for (size_t i = 0; i < a.origin_count; ++i)
    {
        litryn_authored_origin ao;
        litryn_authored_origin bo;
        if (litryn_authored_result_origin(left, left_handle, i, &ao) != LITRYN_OK ||
            litryn_authored_result_origin(right, right_handle, i, &bo) != LITRYN_OK ||
            !origin_equal(ao, bo))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.issue_count; ++i)
    {
        litryn_authored_issue ai;
        litryn_authored_issue bi;
        if (litryn_authored_result_issue(left, left_handle, i, &ai) != LITRYN_OK ||
            litryn_authored_result_issue(right, right_handle, i, &bi) != LITRYN_OK ||
            ai.domain != bi.domain || ai.code != bi.code || ai.has_origin != bi.has_origin ||
            (ai.has_origin && !origin_equal(ai.origin, bi.origin)))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_authored_reuse_result_equal(const litryn_authored_result *left,
                                                 const litryn_authored_result *right,
                                                 bool *out_equal)
{
    litryn_u32 *left_to_right = NULL;
    litryn_u32 *right_to_left = NULL;
    litryn_authored_handle *left_stack = NULL;
    litryn_authored_handle *right_stack = NULL;
    size_t count;
    size_t map_bytes;
    size_t stack_bytes;
    size_t stack_count = 0;
    litryn_result status = LITRYN_OK;
    if (left == NULL || right == NULL || out_equal == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_equal = false;
    count = litryn_authored_result_node_count(left);
    if (count != litryn_authored_result_node_count(right) ||
        litryn_authored_result_source_count(left) != litryn_authored_result_source_count(right) ||
        !multiply_size(count, sizeof(*left_to_right), &map_bytes) ||
        !multiply_size(count, sizeof(*left_stack), &stack_bytes))
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < litryn_authored_result_source_count(left); ++i)
    {
        litryn_authored_source_entry a;
        litryn_authored_source_entry b;
        if (litryn_authored_result_source(left, i, &a) != LITRYN_OK ||
            litryn_authored_result_source(right, i, &b) != LITRYN_OK ||
            !litryn_source_id_equal(a.id, b.id) || a.revision != b.revision || a.length != b.length)
        {
            return LITRYN_OK;
        }
    }
    if (count == 0)
    {
        return LITRYN_OK;
    }
    status =
        litryn_allocate(left->allocator, map_bytes, alignof(litryn_u32), (void **)&left_to_right);
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(left->allocator, map_bytes, alignof(litryn_u32),
                                 (void **)&right_to_left);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(left->allocator, stack_bytes, alignof(litryn_authored_handle),
                                 (void **)&left_stack);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(left->allocator, stack_bytes, alignof(litryn_authored_handle),
                                 (void **)&right_stack);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    for (size_t i = 0; i < count; ++i)
    {
        left_to_right[i] = LITRYN_AUTHORED_INDEX_NONE;
        right_to_left[i] = LITRYN_AUTHORED_INDEX_NONE;
    }
    left_stack[0] = litryn_authored_result_root(left);
    right_stack[0] = litryn_authored_result_root(right);
    stack_count = 1;
    while (stack_count != 0)
    {
        litryn_authored_handle ah = left_stack[--stack_count];
        litryn_authored_handle bh = right_stack[stack_count];
        litryn_authored_node_info ai;
        const bool left_rope_children = left->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF &&
                                        litryn_authored_handle_equal(ah, left->reuse->content);
        const bool right_rope_children = right->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF &&
                                         litryn_authored_handle_equal(bh, right->reuse->content);
        reuse_rope_cursor left_cursor = {0};
        reuse_rope_cursor right_cursor = {0};
        if (ah.index >= count || bh.index >= count ||
            (left_to_right[ah.index] != LITRYN_AUTHORED_INDEX_NONE &&
             left_to_right[ah.index] != bh.index) ||
            (right_to_left[bh.index] != LITRYN_AUTHORED_INDEX_NONE &&
             right_to_left[bh.index] != ah.index) ||
            !generic_node_metadata_equal(left, ah, right, bh) ||
            litryn_authored_result_node(left, ah, &ai) != LITRYN_OK)
        {
            goto done;
        }
        if (left_to_right[ah.index] != LITRYN_AUTHORED_INDEX_NONE)
        {
            continue;
        }
        left_to_right[ah.index] = bh.index;
        right_to_left[bh.index] = ah.index;
        if ((left_rope_children && litryn_reuse_sequence_cursor_init(left->reuse->root_children,
                                                                     &left_cursor) != LITRYN_OK) ||
            (right_rope_children && litryn_reuse_sequence_cursor_init(right->reuse->root_children,
                                                                      &right_cursor) != LITRYN_OK))
        {
            goto done;
        }
        for (size_t i = 0; i < ai.child_count; ++i)
        {
            reuse_rope_item left_item = {0};
            reuse_rope_item right_item = {0};
            if (stack_count >= count)
            {
                goto done;
            }
            const litryn_result left_status =
                left_rope_children
                    ? litryn_reuse_sequence_cursor_next(&left_cursor, &left_item)
                    : litryn_authored_result_child(left, ah, i, &left_stack[stack_count]);
            const litryn_result right_status =
                right_rope_children
                    ? litryn_reuse_sequence_cursor_next(&right_cursor, &right_item)
                    : litryn_authored_result_child(right, bh, i, &right_stack[stack_count]);
            if (left_status != LITRYN_OK || right_status != LITRYN_OK ||
                (left_rope_children &&
                 litryn_reuse_query_ref_to_public(left->reuse, left_item.child,
                                                  &left_stack[stack_count]) != LITRYN_OK) ||
                (right_rope_children &&
                 litryn_reuse_query_ref_to_public(right->reuse, right_item.child,
                                                  &right_stack[stack_count]) != LITRYN_OK))
            {
                goto done;
            }
            ++stack_count;
        }
        for (size_t i = 0; i < ai.entry_count; ++i)
        {
            litryn_authored_entry ae;
            litryn_authored_entry be;
            if (stack_count >= count ||
                litryn_authored_result_entry(left, ah, i, &ae) != LITRYN_OK ||
                litryn_authored_result_entry(right, bh, i, &be) != LITRYN_OK || ae.kind != be.kind)
            {
                goto done;
            }
            left_stack[stack_count] = ae.target;
            right_stack[stack_count++] = be.target;
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_node_info ai;
        litryn_authored_handle ah = {(litryn_u32)i};
        litryn_authored_handle bh = {left_to_right[i]};
        if (bh.index == LITRYN_AUTHORED_INDEX_NONE ||
            litryn_authored_result_node(left, ah, &ai) != LITRYN_OK)
        {
            goto done;
        }
        for (size_t j = 0; j < ai.reference_count; ++j)
        {
            litryn_authored_reference ar;
            litryn_authored_reference br;
            if (litryn_authored_result_reference(left, ah, j, &ar) != LITRYN_OK ||
                litryn_authored_result_reference(right, bh, j, &br) != LITRYN_OK ||
                ar.kind != br.kind || left_to_right[ar.target.index] != br.target.index)
            {
                goto done;
            }
        }
    }
    *out_equal = true;
done:
    litryn_deallocate(left->allocator, right_stack, stack_bytes, alignof(litryn_authored_handle));
    litryn_deallocate(left->allocator, left_stack, stack_bytes, alignof(litryn_authored_handle));
    litryn_deallocate(left->allocator, right_to_left, map_bytes, alignof(litryn_u32));
    litryn_deallocate(left->allocator, left_to_right, map_bytes, alignof(litryn_u32));
    return status;
}

static litryn_result rope_check_summary(const reuse_rope *rope, size_t *out_items,
                                        size_t *out_width, size_t *out_nodes, litryn_u64 *out_first,
                                        litryn_u64 *out_last, bool *out_issues)
{
    size_t items = 0;
    size_t width = 0;
    size_t nodes = 1;
    litryn_u64 first;
    litryn_u64 last;
    bool issues = false;
    bool incomplete = false;
    if (rope == NULL || out_items == NULL || out_width == NULL || out_nodes == NULL ||
        out_first == NULL || out_last == NULL || out_issues == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (rope->leaf)
    {
        if (rope->as.leaf.count == 0 || rope->as.leaf.count > REUSE_ROPE_LEAF_CAPACITY)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        items = rope->as.leaf.count;
        first = rope->as.leaf.items[0].order_key;
        last = rope->as.leaf.items[items - 1].order_key;
        for (size_t i = 0; i < items; ++i)
        {
            size_t item_width;
            if (rope->as.leaf.before[i] != width ||
                (i != 0 &&
                 rope->as.leaf.items[i - 1].order_key >= rope->as.leaf.items[i].order_key) ||
                !add_size(rope->as.leaf.items[i].gap_before, rope->as.leaf.items[i].extent,
                          &item_width) ||
                !add_size(width, item_width, &width))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            issues = issues || rope->as.leaf.items[i].subtree_issues;
            incomplete = incomplete || rope->as.leaf.items[i].subtree_incomplete;
        }
        if (rope->height != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else
    {
        size_t left_items;
        size_t right_items;
        size_t left_width;
        size_t right_width;
        size_t left_nodes;
        size_t right_nodes;
        litryn_u64 left_first;
        litryn_u64 left_last;
        litryn_u64 right_first;
        litryn_u64 right_last;
        bool left_issues, right_issues;
        if (rope_check_summary(rope->as.branch.left, &left_items, &left_width, &left_nodes,
                               &left_first, &left_last, &left_issues) != LITRYN_OK ||
            rope_check_summary(rope->as.branch.right, &right_items, &right_width, &right_nodes,
                               &right_first, &right_last, &right_issues) != LITRYN_OK ||
            left_last >= right_first || !add_size(left_items, right_items, &items) ||
            !add_size(left_width, right_width, &width) ||
            !add_size(left_nodes, right_nodes, &nodes) || !add_size(nodes, 1, &nodes) ||
            rope->as.branch.left->height > rope->as.branch.right->height + 1 ||
            rope->as.branch.right->height > rope->as.branch.left->height + 1 ||
            rope->height != (rope->as.branch.left->height > rope->as.branch.right->height
                                 ? rope->as.branch.left->height
                                 : rope->as.branch.right->height) +
                                1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        first = left_first;
        last = right_last;
        issues = left_issues || right_issues;
        incomplete = rope->as.branch.left->has_incomplete || rope->as.branch.right->has_incomplete;
    }
    if (rope->item_count != items || rope->source_width != width || rope->node_count != nodes ||
        rope->first_key != first || rope->last_key != last || rope->has_issues != issues ||
        rope->has_incomplete != incomplete)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_items = items;
    *out_width = width;
    *out_nodes = nodes;
    *out_first = first;
    *out_last = last;
    *out_issues = issues;
    return LITRYN_OK;
}

/* A root item's body: a well-formed sequence inside the item, each item's groups located at its
 * key under the root item's. */
static litryn_result body_check(const litryn_authored_reuse_result *reuse,
                                const reuse_rope_item *root)
{
    size_t items;
    size_t width;
    size_t nodes;
    litryn_u64 first;
    litryn_u64 last;
    bool issues;
    litryn_result status =
        rope_check_summary(root->body, &items, &width, &nodes, &first, &last, &issues);
    if (status == LITRYN_OK &&
        (root->body_start > root->extent || width > root->extent - root->body_start))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; status == LITRYN_OK && i < items; ++i)
    {
        reuse_rope_item item;
        if (litryn_reuse_sequence_get(root->body, i, &item, NULL) != LITRYN_OK || item.body ||
            item.group == 0 || item.group_count == 0 ||
            item.group > UINT32_MAX - (item.group_count - 1) ||
            (size_t)item.group + item.group_count > reuse->locators.count)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        for (litryn_u32 g = 0; status == LITRYN_OK && g < item.group_count; ++g)
        {
            if (pv_get(&reuse->locators, item.group + g) != item.order_key ||
                pv_get(&reuse->parents, item.group + g) != root->order_key)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    (void)nodes;
    (void)first;
    (void)last;
    (void)issues;
    return status;
}

litryn_result litryn_authored_reuse_result_check(const litryn_authored_result *result)
{
    litryn_authored_reuse_result *reuse;
    litryn_u32 *parents = NULL;
    size_t parent_bytes;
    size_t width;
    size_t page_count = 0;
    size_t node_capacity = 0;
    size_t name_capacity = 0;
    litryn_result status = LITRYN_OK;
    if (result == NULL || result->reuse == NULL ||
        result->contract_version != LITRYN_AUTHORED_CONTRACT_VERSION ||
        result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        !litryn_source_id_is_valid(result->reuse->source.id) || result->reuse->node_count < 2 ||
        result->reuse->node_count >= LITRYN_AUTHORED_INDEX_NONE ||
        result->reuse->forward_nodes.count != result->reuse->node_count ||
        result->reuse->forward_names.count != result->reuse->name_count ||
        result->reuse->catalog_node_capacity < result->reuse->node_count ||
        result->reuse->catalog_name_capacity < result->reuse->name_count ||
        !multiply_size(result->reuse->node_count, sizeof(*parents), &parent_bytes))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    reuse = result->reuse;
    status =
        litryn_allocate(result->allocator, parent_bytes, alignof(litryn_u32), (void **)&parents);
    if (status != LITRYN_OK)
    {
        return status;
    }
    memset(parents, 0, parent_bytes);
    for (size_t page_id = 1; status == LITRYN_OK && page_id < reuse->catalog.count; ++page_id)
    {
        reuse_view *view = catalog_get(reuse, (litryn_u32)page_id);
        if (view != NULL)
        {
            size_t occupied_nodes = 0;
            size_t occupied_names = 0;
            if (view->page == NULL || view->page->id != page_id ||
                !add_size(node_capacity, view->page->node_count, &node_capacity) ||
                !add_size(name_capacity, view->page->name_count, &name_capacity))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            ++page_count;
            for (litryn_u32 slot = 0; slot < view->page->node_count; ++slot)
            {
                if (bitmap_get(view->occupied_nodes, slot))
                {
                    ++occupied_nodes;
                    if (view->reverse_nodes[slot] >= reuse->node_count ||
                        pv_get(&reuse->forward_nodes, view->reverse_nodes[slot]) !=
                            make_ref((litryn_u32)page_id, slot))
                    {
                        status = LITRYN_ERROR_INVALID_ARGUMENT;
                        break;
                    }
                }
                else if (view->reverse_nodes[slot] != LITRYN_AUTHORED_INDEX_NONE)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
            }
            for (litryn_u32 slot = 0; status == LITRYN_OK && slot < view->page->name_count; ++slot)
            {
                if (bitmap_get(view->occupied_names, slot))
                {
                    ++occupied_names;
                    if (view->reverse_names[slot] >= reuse->name_count ||
                        pv_get(&reuse->forward_names, view->reverse_names[slot]) !=
                            make_ref((litryn_u32)page_id, slot))
                    {
                        status = LITRYN_ERROR_INVALID_ARGUMENT;
                        break;
                    }
                }
                else if (view->reverse_names[slot] != LITRYN_AUTHORED_INDEX_NONE)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
            }
            (void)occupied_nodes;
            (void)occupied_names;
        }
    }
    if (status == LITRYN_OK &&
        (page_count != reuse->live_pages || node_capacity != reuse->catalog_node_capacity ||
         name_capacity != reuse->catalog_name_capacity))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; status == LITRYN_OK && i < reuse->node_count; ++i)
    {
        litryn_authored_handle handle = {(litryn_u32)i};
        litryn_authored_node_info info;
        status = litryn_authored_result_node(result, handle, &info);
        for (size_t j = 0; status == LITRYN_OK && j < info.child_count; ++j)
        {
            litryn_authored_handle child;
            status = litryn_authored_result_child(result, handle, j, &child);
            if (status == LITRYN_OK &&
                (child.index >= reuse->node_count || parents[child.index] == UINT32_MAX))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else if (status == LITRYN_OK)
            {
                ++parents[child.index];
            }
        }
        for (size_t j = 0; status == LITRYN_OK && j < info.entry_count; ++j)
        {
            litryn_authored_entry entry;
            status = litryn_authored_result_entry(result, handle, j, &entry);
            if (status == LITRYN_OK && (entry.target.index >= reuse->node_count ||
                                        parents[entry.target.index] == UINT32_MAX))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else if (status == LITRYN_OK)
            {
                ++parents[entry.target.index];
            }
        }
        for (size_t j = 0; status == LITRYN_OK && j < info.reference_count; ++j)
        {
            litryn_authored_reference reference;
            status = litryn_authored_result_reference(result, handle, j, &reference);
            if (status == LITRYN_OK && reference.target.index >= reuse->node_count)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        for (size_t j = 0; status == LITRYN_OK && j < info.origin_count; ++j)
        {
            litryn_authored_origin origin;
            status = litryn_authored_result_origin(result, handle, j, &origin);
            if (status == LITRYN_OK &&
                (origin.source_entry != 0 || origin.start > reuse->source.length ||
                 origin.length > reuse->source.length - origin.start))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        for (size_t j = 0; status == LITRYN_OK && j < info.issue_count; ++j)
        {
            litryn_authored_issue issue;
            status = litryn_authored_result_issue(result, handle, j, &issue);
        }
    }
    if (status == LITRYN_OK)
    {
        for (size_t i = 0; i < reuse->node_count; ++i)
        {
            if ((i == reuse->root.index && parents[i] != 0) ||
                (i != reuse->root.index && parents[i] != 1))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
        }
    }
    width = reuse->root_children == NULL ? 0 : reuse->root_children->source_width;
    if (status == LITRYN_OK && reuse->root_children != NULL)
    {
        size_t items;
        size_t checked_width;
        size_t nodes;
        litryn_u64 first;
        litryn_u64 last;
        bool issues;
        status = rope_check_summary(reuse->root_children, &items, &checked_width, &nodes, &first,
                                    &last, &issues);
        for (size_t i = 0; status == LITRYN_OK && i < items; ++i)
        {
            reuse_rope_item item;
            if (litryn_reuse_sequence_get(reuse->root_children, i, &item, NULL) != LITRYN_OK ||
                item.group == 0 || item.group_count == 0 ||
                item.group > UINT32_MAX - (item.group_count - 1) ||
                (size_t)item.group + item.group_count > reuse->locators.count)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (litryn_u32 group_offset = 0;
                 status == LITRYN_OK && group_offset < item.group_count; ++group_offset)
            {
                if (pv_get(&reuse->locators, item.group + group_offset) != item.order_key ||
                    pv_get(&reuse->parents, item.group + group_offset) != 0)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            if (status == LITRYN_OK && item.body != NULL)
            {
                status = body_check(reuse, &item);
            }
        }
        (void)checked_width;
        (void)nodes;
        (void)first;
        (void)last;
        (void)issues;
    }
    if (status == LITRYN_OK &&
        (!add_size(width, reuse->tail_gap, &width) || width != reuse->source.length))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        litryn_authored_node_info root_info;
        litryn_authored_node_info content_info;
        litryn_authored_handle root_content;
        litryn_authored_reference body;
        if (litryn_authored_result_node(result, reuse->root, &root_info) != LITRYN_OK ||
            root_info.kind != LITRYN_AUTHORED_DOCUMENT || root_info.child_count != 1 ||
            litryn_authored_result_child(result, reuse->root, 0, &root_content) != LITRYN_OK ||
            !litryn_authored_handle_equal(root_content, reuse->content) ||
            litryn_authored_result_node(result, reuse->content, &content_info) != LITRYN_OK ||
            content_info.kind != LITRYN_AUTHORED_CONTENT ||
            root_info.reference_count != (reuse->configuration_ref == REUSE_REF_NONE ? 1u : 2u) ||
            litryn_authored_result_reference(result, reuse->root, 0, &body) != LITRYN_OK ||
            body.kind != LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT ||
            !litryn_authored_handle_equal(body.target, reuse->content))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (status == LITRYN_OK)
    {
        litryn_authored_configuration_info summary;
        const bool configured = reuse->configuration_ref != REUSE_REF_NONE;
        status = litryn_authored_result_configuration(result, reuse->root, &summary);
        if (status == LITRYN_OK && (summary.declaration_count != (configured ? 1u : 0u) ||
                                    summary.structurally_valid != configured))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (status == LITRYN_OK && configured)
        {
            litryn_authored_handle expected;
            litryn_authored_reference reference;
            litryn_authored_node_info info;
            litryn_authored_construct_info construct;
            if (litryn_reuse_query_ref_to_public(reuse, reuse->configuration_ref, &expected) !=
                    LITRYN_OK ||
                litryn_authored_result_reference(result, reuse->root, 1, &reference) != LITRYN_OK ||
                reference.kind != LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION ||
                !litryn_authored_handle_equal(reference.target, expected) ||
                litryn_authored_result_node(result, expected, &info) != LITRYN_OK ||
                info.issue_count != 0 ||
                (info.flags &
                 (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
                  LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) != 0 ||
                litryn_authored_result_construct(result, expected, &construct) != LITRYN_OK ||
                construct.core_form != LITRYN_AUTHORED_CORE_DOCUMENT)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_deallocate(result->allocator, parents, parent_bytes, alignof(litryn_u32));
    return status;
}

litryn_authored_measurement litryn_authored_reuse_measure(const litryn_authored_result *result)
{
    litryn_authored_measurement measurement = {0};
    if (result == NULL || result->reuse == NULL)
    {
        return measurement;
    }
    measurement.nodes = result->reuse->node_count;
    measurement.names = result->reuse->name_count;
    for (size_t i = 0; i < result->reuse->node_count; ++i)
    {
        litryn_authored_handle handle = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(result, handle, &info) != LITRYN_OK)
        {
            return (litryn_authored_measurement){0};
        }
        measurement.ownership_relations += info.child_count + info.entry_count;
        measurement.reference_relations += info.reference_count;
        measurement.origins += info.origin_count;
        measurement.issues += info.issue_count;
        if (info.kind == LITRYN_AUTHORED_TEXT || info.kind == LITRYN_AUTHORED_STRING_LITERAL)
        {
            size_t count = 0;
            (void)(info.kind == LITRYN_AUTHORED_TEXT
                       ? litryn_authored_result_text_fragment_count(result, handle, &count)
                       : litryn_authored_result_string_fragment_count(result, handle, &count));
            if (info.kind == LITRYN_AUTHORED_TEXT)
            {
                measurement.text_fragments += count;
            }
            else
            {
                measurement.string_fragments += count;
            }
        }
    }
    measurement.origin_groups =
        result->reuse->root_children == NULL ? 1 : result->reuse->root_children->item_count + 1;
    measurement.records = measurement.nodes + measurement.names + measurement.origins +
                          measurement.issues + measurement.ownership_relations +
                          measurement.reference_relations + measurement.text_fragments +
                          measurement.string_fragments;
    measurement.minimum_payload_bytes = measurement.nodes * sizeof(reuse_node) +
                                        measurement.origins * sizeof(reuse_origin) +
                                        measurement.ownership_relations * sizeof(reuse_entry);
    for (size_t page = 1; page < result->reuse->catalog.count; ++page)
    {
        if (pv_get(&result->reuse->catalog, page) != 0)
        {
            ++measurement.allocated_blocks;
        }
    }
    return measurement;
}

static size_t shared_sequence_node_count(const reuse_rope *rope)
{
    size_t count;
    if (rope == NULL)
    {
        return 0;
    }
    count = rope->reference_count > 1 ? 1 : 0;
    if (!rope->leaf)
    {
        count += shared_sequence_node_count(rope->as.branch.left);
        count += shared_sequence_node_count(rope->as.branch.right);
    }
    return count;
}

static size_t pv_node_count(const reuse_pv_node *node)
{
    size_t count = 0;
    if (node == NULL)
    {
        return 0;
    }
    count = 1;
    if (!node->leaf)
    {
        for (size_t i = 0; i < REUSE_PV_FANOUT; ++i)
        {
            count += pv_node_count(node->as.children[i]);
        }
    }
    return count;
}

litryn_result
litryn_authored_reuse_get_storage_state(const litryn_authored_result *result,
                                        const litryn_authored_result *comparison,
                                        litryn_authored_reuse_storage_state *out_state)
{
    const litryn_authored_reuse_result *reuse;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL || out_state == NULL ||
        (comparison != NULL &&
         (comparison->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF || comparison->reuse == NULL)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    reuse = result->reuse;
    if (reuse->catalog_node_capacity < reuse->node_count ||
        reuse->catalog_name_capacity < reuse->name_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_state = (litryn_authored_reuse_storage_state){0};
    out_state->root_children = reuse->root_children == NULL ? 0 : reuse->root_children->item_count;
    out_state->sequence_height = reuse->root_children == NULL ? 0 : reuse->root_children->height;
    out_state->sequence_nodes = reuse->root_children == NULL ? 0 : reuse->root_children->node_count;
    out_state->shared_sequence_nodes = shared_sequence_node_count(reuse->root_children);
    out_state->catalog_entries = reuse->live_pages;
    out_state->semantic_pages = reuse->live_pages;
    out_state->live_node_slots = reuse->node_count;
    out_state->unused_node_slots = reuse->catalog_node_capacity - reuse->node_count;
    out_state->live_name_slots = reuse->name_count;
    out_state->unused_name_slots = reuse->catalog_name_capacity - reuse->name_count;
    out_state->domain_live_bytes = reuse->domain->live_bytes;
    out_state->domain_peak_bytes = reuse->domain->peak_bytes;
    out_state->domain_allocation_calls = reuse->domain->allocation_calls;
    out_state->domain_release_calls = reuse->domain->deallocation_calls;
    out_state->domain_pages_reclaimed = reuse->domain->pages_reclaimed;
    out_state->forward_node_map_nodes = pv_node_count(reuse->forward_nodes.root);
    out_state->forward_name_map_nodes = pv_node_count(reuse->forward_names.root);
    out_state->catalog_map_nodes = pv_node_count(reuse->catalog.root);
    out_state->locator_map_nodes = pv_node_count(reuse->locators.root);
    out_state->forward_node_map_depth =
        reuse->forward_nodes.root == NULL ? 0 : (size_t)reuse->forward_nodes.depth + 1;
    out_state->forward_name_map_depth =
        reuse->forward_names.root == NULL ? 0 : (size_t)reuse->forward_names.depth + 1;
    out_state->catalog_map_depth =
        reuse->catalog.root == NULL ? 0 : (size_t)reuse->catalog.depth + 1;
    out_state->locator_map_depth =
        reuse->locators.root == NULL ? 0 : (size_t)reuse->locators.depth + 1;
    out_state->page_id_high_water = reuse->domain->next_page_id - 1;
    out_state->origin_group_id_high_water = reuse->domain->next_group_id - 1;
    if (comparison != NULL && comparison->reuse->domain == reuse->domain)
    {
        for (size_t id = 1; id < reuse->catalog.count; ++id)
        {
            reuse_view *left = catalog_get(reuse, (litryn_u32)id);
            reuse_view *right = catalog_get(comparison->reuse, (litryn_u32)id);
            if (left != NULL && right != NULL && left->page == right->page)
            {
                ++out_state->shared_semantic_pages;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_probe_root_child(const litryn_authored_result *result,
                                                     size_t index,
                                                     litryn_authored_reuse_probe *out_probe)
{
    reuse_rope_item item;
    const reuse_rope *leaf = NULL;
    reuse_view *view;
    reuse_node *node;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        result->reuse == NULL || out_probe == NULL ||
        litryn_reuse_sequence_get_with_leaf(result->reuse->root_children, index, &item, &leaf) !=
            LITRYN_OK ||
        litryn_reuse_query_lookup_node_ref(result->reuse, item.child, &view, &node) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)node;
    *out_probe = (litryn_authored_reuse_probe){
        .semantic_page_identity = (litryn_u64)(uintptr_t)view->page,
        .semantic_record_identity = item.child,
        .origin_group_identity = item.group,
        .sequence_leaf_identity = (litryn_u64)(uintptr_t)leaf,
        .placement_key = item.order_key,
    };
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_probe_node(const litryn_authored_result *result,
                                               litryn_authored_handle handle,
                                               litryn_authored_reuse_probe *out_probe)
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
    *out_probe = (litryn_authored_reuse_probe){
        .semantic_page_identity = (litryn_u64)(uintptr_t)view->page,
        .semantic_record_identity = ref,
        .origin_group_identity = 0,
        .sequence_leaf_identity = 0,
        .placement_key = 0,
    };
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_probe_origin(const litryn_authored_result *result,
                                                 litryn_authored_handle owner, size_t index,
                                                 litryn_authored_reuse_origin_probe *out_probe)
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
    *out_probe = (litryn_authored_reuse_origin_probe){
        .group = origin.group,
        .placement_key = key,
        .current_group_base = base,
    };
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_test_rekey(const litryn_authored_result *result,
                                               litryn_u64 stride,
                                               litryn_authored_result **out_result)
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

litryn_result litryn_authored_reuse_test_corrupt_summary(const litryn_authored_result *result,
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

litryn_result litryn_authored_reuse_test_fail_retain(const litryn_authored_result *result,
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
