#include "authored_check.h"
#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include "authored_reuse_store.h"
#include "litryn/vector.h"
#include <stdlib.h>
#include <string.h>

/* Whether two origins are one, the right one `moved` bytes further on. */
static bool origin_equal(litryn_authored_origin left, litryn_authored_origin right, size_t moved)
{
    return left.source_entry == right.source_entry && left.start + moved == right.start &&
           left.length == right.length && left.role == right.role &&
           left.occurrence == right.occurrence;
}

static bool generic_name_equal(const litryn_authored_result *left, litryn_authored_name left_name,
                               const litryn_authored_result *right, litryn_authored_name right_name,
                               size_t moved)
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
            !origin_equal(a, b, moved))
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
                                       litryn_authored_handle right_handle, size_t moved)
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
                        !origin_equal(a.origin, b.origin, moved) ||
                        (a.has_secondary_origin &&
                         !origin_equal(a.secondary_origin, b.secondary_origin, moved)))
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
                        !origin_equal(a.origin, b.origin, moved) ||
                        (a.has_secondary_origin &&
                         !origin_equal(a.secondary_origin, b.secondary_origin, moved)))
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
                   a.core_form == b.core_form && a.has_name == b.has_name &&
                   (!a.has_name || generic_name_equal(left, a.name, right, b.name, moved));
        }
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
        {
            litryn_authored_name a;
            litryn_authored_name b;
            return litryn_authored_result_name(left, left_handle, &a) == LITRYN_OK &&
                   litryn_authored_result_name(right, right_handle, &b) == LITRYN_OK &&
                   generic_name_equal(left, a, right, b, moved);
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

/* Whether two nodes say the same but for the nodes they hold, the right one `moved` bytes further
 * on: of its children it holds `apart` elsewhere, and only `flags` tell of itself. */
static bool node_equal(const litryn_authored_result *left, litryn_authored_handle left_handle,
                       const litryn_authored_result *right, litryn_authored_handle right_handle,
                       size_t moved, size_t apart, litryn_u32 flags)
{
    litryn_authored_node_info a;
    litryn_authored_node_info b;
    if (litryn_authored_result_node(left, left_handle, &a) != LITRYN_OK ||
        litryn_authored_result_node(right, right_handle, &b) != LITRYN_OK || a.kind != b.kind ||
        ((a.flags ^ b.flags) & flags) != 0 || a.child_count < apart ||
        a.child_count - apart != b.child_count || a.entry_count != b.entry_count ||
        a.reference_count != b.reference_count || a.origin_count != b.origin_count ||
        a.issue_count != b.issue_count ||
        !generic_node_payload_equal(left, left_handle, a.kind, right, right_handle, moved))
    {
        return false;
    }
    for (size_t i = 0; i < a.origin_count; ++i)
    {
        litryn_authored_origin ao;
        litryn_authored_origin bo;
        if (litryn_authored_result_origin(left, left_handle, i, &ao) != LITRYN_OK ||
            litryn_authored_result_origin(right, right_handle, i, &bo) != LITRYN_OK ||
            !origin_equal(ao, bo, moved))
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
            (ai.has_origin && !origin_equal(ai.origin, bi.origin, moved)))
        {
            return false;
        }
    }
    return true;
}

/* Two nodes to compare. */
typedef struct node_pair
{
    litryn_authored_handle left, right;
} node_pair;

/* The children two nodes have, on `stack` in pairs. What the right one takes over is passed: *equal
 * false where that is not the left one's own children at that place. */
static litryn_result pair_children(const litryn_authored_result *left,
                                   const litryn_authored_result *right, node_pair of,
                                   size_t children, const litryn_authored_taken *taken,
                                   size_t count, size_t moved, litryn_vector *stack, bool *equal)
{
    litryn_authored_child_reader left_reader = {0};
    litryn_authored_child_reader right_reader = {0};
    litryn_result status = LITRYN_OK;
    size_t i = 0;
    size_t at = 0;
    while (status == LITRYN_OK && *equal && (count != 0 || i < children))
    {
        if (count != 0 && taken->at == at)
        {
            *equal = litryn_authored_handle_equal(taken->was, of.left) && taken->first == i &&
                     taken->count <= children - i && taken->moved == moved;
            i += taken->count;
            ++taken;
            --count;
            continue;
        }
        node_pair pair;
        *equal = i < children;
        if (*equal)
        {
            status = litryn_authored_read_child(left, of.left, i++, &left_reader, &pair.left);
        }
        if (*equal && status == LITRYN_OK)
        {
            status = litryn_authored_read_child(right, of.right, at++, &right_reader, &pair.right);
        }
        if (*equal && status == LITRYN_OK)
        {
            status = litryn_vector_append(stack, &pair, 1);
        }
    }
    return status;
}

litryn_result litryn_authored_subtree_equal(const litryn_authored_result *left,
                                            litryn_authored_handle left_root,
                                            const litryn_authored_result *right,
                                            litryn_authored_handle right_root,
                                            const litryn_authored_taken *taken, size_t taken_count,
                                            size_t moved, bool *out_equal)
{
    /* An issue in a node it holds is that one's to tell. */
    const litryn_u32 flags = ~(litryn_u32)LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES;
    litryn_vector stack;
    node_pair pair = {.left = left_root, .right = right_root};
    bool equal = true;
    litryn_result status =
        litryn_vector_init(&stack, left->allocator, sizeof(node_pair), alignof(node_pair));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&stack, &pair, 1);
    }
    while (status == LITRYN_OK && equal && stack.length != 0)
    {
        const node_pair at = ((const node_pair *)stack.data)[--stack.length];
        litryn_authored_node_info info;
        size_t count;
        const litryn_authored_taken *own =
            litryn_authored_reuse_taken(taken, taken_count, at.right, &count);
        size_t apart = 0;
        for (size_t i = 0; i < count; ++i)
        {
            apart += own[i].count;
        }
        equal = node_equal(left, at.left, right, at.right, moved, apart, flags);
        status = litryn_authored_result_node(left, at.left, &info);
        /* A reference names a node outside the subtree. */
        equal = equal && status == LITRYN_OK && info.reference_count == 0;
        if (equal)
        {
            status =
                pair_children(left, right, at, info.child_count, own, count, moved, &stack, &equal);
        }
        for (size_t i = 0; status == LITRYN_OK && equal && i < info.entry_count; ++i)
        {
            litryn_authored_entry a;
            litryn_authored_entry b;
            status = litryn_authored_result_entry(left, at.left, i, &a);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_entry(right, at.right, i, &b);
            }
            if (status == LITRYN_OK)
            {
                equal = a.kind == b.kind;
                pair = (node_pair){.left = a.target, .right = b.target};
                status = litryn_vector_append(&stack, &pair, 1);
            }
        }
    }
    litryn_vector_destroy(&stack);
    *out_equal = status == LITRYN_OK && equal;
    return status;
}

litryn_result litryn_authored_reuse_result_equal(const litryn_authored_result *left,
                                                 const litryn_authored_result *right,
                                                 bool *out_equal)
{
    litryn_u32 *left_to_right = NULL;
    litryn_u32 *right_to_left = NULL;
    litryn_authored_handle *left_stack = NULL;
    litryn_authored_handle *right_stack = NULL;
    size_t count = 0; /* Live nodes, as many on each side. */
    size_t left_count;
    size_t right_count;
    size_t left_bytes;
    size_t right_bytes;
    size_t stack_bytes;
    size_t stack_count = 0;
    litryn_result status = LITRYN_OK;
    if (left == NULL || right == NULL || out_equal == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_equal = false;
    left_count = litryn_authored_result_node_count(left);
    right_count = litryn_authored_result_node_count(right);
    size_t right_live = 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(left, &h);)
    {
        ++count;
    }
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(right, &h);)
    {
        ++right_live;
    }
    if (count != right_live ||
        litryn_authored_result_source_count(left) != litryn_authored_result_source_count(right) ||
        !multiply_size(left_count, sizeof(*left_to_right), &left_bytes) ||
        !multiply_size(right_count, sizeof(*right_to_left), &right_bytes) ||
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
        litryn_allocate(left->allocator, left_bytes, alignof(litryn_u32), (void **)&left_to_right);
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(left->allocator, right_bytes, alignof(litryn_u32),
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
    for (size_t i = 0; i < left_count; ++i)
    {
        left_to_right[i] = LITRYN_AUTHORED_INDEX_NONE;
    }
    for (size_t i = 0; i < right_count; ++i)
    {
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
        litryn_authored_child_reader left_reader = {0};
        litryn_authored_child_reader right_reader = {0};
        if (ah.index >= left_count || bh.index >= right_count ||
            (left_to_right[ah.index] != LITRYN_AUTHORED_INDEX_NONE &&
             left_to_right[ah.index] != bh.index) ||
            (right_to_left[bh.index] != LITRYN_AUTHORED_INDEX_NONE &&
             right_to_left[bh.index] != ah.index) ||
            !node_equal(left, ah, right, bh, 0, 0, UINT32_MAX) ||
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
        for (size_t i = 0; i < ai.child_count; ++i)
        {
            if (stack_count >= count ||
                litryn_authored_read_child(left, ah, i, &left_reader, &left_stack[stack_count]) !=
                    LITRYN_OK ||
                litryn_authored_read_child(right, bh, i, &right_reader,
                                           &right_stack[stack_count]) != LITRYN_OK)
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
    for (litryn_authored_handle ah = litryn_authored_handle_null();
         litryn_authored_result_next_node(left, &ah);)
    {
        litryn_authored_node_info ai;
        litryn_authored_handle bh = {left_to_right[ah.index]};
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
                ar.kind != br.kind || ar.target.index >= left_count ||
                left_to_right[ar.target.index] != br.target.index)
            {
                goto done;
            }
        }
    }
    *out_equal = true;
done:
    litryn_deallocate(left->allocator, right_stack, stack_bytes, alignof(litryn_authored_handle));
    litryn_deallocate(left->allocator, left_stack, stack_bytes, alignof(litryn_authored_handle));
    litryn_deallocate(left->allocator, right_to_left, right_bytes, alignof(litryn_u32));
    litryn_deallocate(left->allocator, left_to_right, left_bytes, alignof(litryn_u32));
    return status;
}

static litryn_result rope_check_summary(const reuse_rope *rope, size_t *out_items,
                                        size_t *out_width, size_t *out_nodes, litryn_u64 *out_first,
                                        litryn_u64 *out_last, litryn_u32 *out_above)
{
    size_t items = 0;
    size_t width = 0;
    size_t nodes = 1;
    litryn_u64 first;
    litryn_u64 last;
    litryn_u32 above = 0;
    if (rope == NULL || out_items == NULL || out_width == NULL || out_nodes == NULL ||
        out_first == NULL || out_last == NULL || out_above == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (rope->leaf)
    {
        if (rope->item_count == 0 || rope->item_count > REUSE_ROPE_LEAF_CAPACITY)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        items = rope->item_count;
        first = rope->items[0].order_key;
        last = rope->items[items - 1].order_key;
        for (size_t i = 0; i < items; ++i)
        {
            size_t item_width;
            if (rope->items[i].before != width ||
                (i != 0 && rope->items[i - 1].order_key >= rope->items[i].order_key) ||
                !add_size(rope->items[i].gap_before, rope->items[i].extent, &item_width) ||
                !add_size(width, item_width, &width))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            above |= rope->items[i].above;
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
        litryn_u32 left_above;
        litryn_u32 right_above;
        if (rope_check_summary(rope->left, &left_items, &left_width, &left_nodes, &left_first,
                               &left_last, &left_above) != LITRYN_OK ||
            rope_check_summary(rope->right, &right_items, &right_width, &right_nodes, &right_first,
                               &right_last, &right_above) != LITRYN_OK ||
            left_last >= right_first || !add_size(left_items, right_items, &items) ||
            !add_size(left_width, right_width, &width) ||
            !add_size(left_nodes, right_nodes, &nodes) || !add_size(nodes, 1, &nodes) ||
            rope->left->height > rope->right->height + 1 ||
            rope->right->height > rope->left->height + 1 ||
            rope->height != (rope->left->height > rope->right->height ? rope->left->height
                                                                      : rope->right->height) +
                                1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        first = left_first;
        last = right_last;
        above = left_above | right_above;
    }
    if (rope->item_count != items || rope->source_width != width || rope->node_count != nodes ||
        rope->first_key != first || rope->last_key != last || rope->above != above)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_items = items;
    *out_width = width;
    *out_nodes = nodes;
    *out_first = first;
    *out_last = last;
    *out_above = above;
    return LITRYN_OK;
}

/* Body `id` (0: the document's own): a well-formed sequence, each item's group placed at its key in
 * it, over the bytes and with the state of its child. One inside an item is named by the node whose
 * children they are, of that item's group, and starts where that node does. */
static litryn_result body_check(const litryn_authored_result *result, litryn_u32 id)
{
    const litryn_authored_reuse_result *reuse = result->reuse;
    const reuse_rope *rope = body_items(reuse, id);
    size_t items = 0;
    size_t width = 0;
    size_t nodes = 0;
    size_t base = 0;
    litryn_u64 first = 0;
    litryn_u64 last = 0;
    litryn_u32 above = 0;
    const reuse_body *held = id == 0 ? NULL : body_get(reuse, id);
    litryn_result status =
        rope == NULL && (held == NULL || held->group == 0)
            ? LITRYN_OK
            : rope_check_summary(rope, &items, &width, &nodes, &first, &last, &above);
    if (status == LITRYN_OK && held != NULL && held->group == 0)
    {
        /* A file's: from its first byte. */
        const litryn_authored_source_entry *file =
            held->entry == 0 ? NULL : source_entry(reuse, held->entry);
        status = file == NULL || held->start != 0 || width > file->length ||
                         reuse->book->files[held->entry - 1].body != id
                     ? LITRYN_ERROR_INVALID_ARGUMENT
                     : LITRYN_OK;
    }
    else if (status == LITRYN_OK && held != NULL)
    {
        const reuse_body *body = held;
        reuse_view *view;
        reuse_node *node;
        litryn_authored_handle holder;
        reuse_group_place place = {0};
        size_t start = 0;
        size_t end = 0;
        status = litryn_reuse_query_lookup_node_ref(reuse, body->holder, &view, &node);
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_ref_to_public(reuse, body->holder, &holder);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_group_base(reuse, body->group, &place);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_bytes(result, holder, &start, &end);
        }
        if (status == LITRYN_OK &&
            (!may_hold_body(node->kind) || node->children.start != REUSE_BODY_CHILDREN ||
             node->children.count != id || node->origins.count == 0 ||
             page_origins(view->page)[node->origins.start].group != body->group ||
             start != place.base + body->start || body->start > place.item.extent ||
             width > place.item.extent - body->start))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        base = start;
    }
    for (size_t i = 0; status == LITRYN_OK && i < items; ++i)
    {
        reuse_rope_item item;
        litryn_authored_handle child;
        litryn_authored_node_info info;
        size_t prefix;
        size_t start = 0;
        size_t end = 0;
        status = litryn_reuse_sequence_get(rope, i, &item, &prefix);
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_ref_to_public(reuse, item.child, &child);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(result, child, &info);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_bytes(result, child, &start, &end);
        }
        if (status == LITRYN_OK &&
            (item.group == 0 || pv_get(&reuse->locators, item.group) != item.order_key ||
             pv_get(&reuse->parents, item.group) != id ||
             start != base + prefix + item.gap_before || end - start != item.extent ||
             item.above != litryn_reuse_query_above(result, child, info.flags)))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return status;
}

/* The document refers to its Content and then to the \document declarations there that are the main
 * file's, in order, each after the first a conflict at its own bytes. */
static litryn_result check_declarations(const litryn_authored_result *result)
{
    const litryn_authored_reuse_result *reuse = result->reuse;
    litryn_authored_configuration_info said;
    litryn_authored_node_info root;
    size_t count = 0;
    bool valid = false;
    litryn_result status = litryn_authored_result_configuration(result, reuse->root, &said);
    status = status == LITRYN_OK ? litryn_authored_result_node(result, reuse->root, &root) : status;
    size_t conflicts = 0;
    litryn_authored_node_info content = {0};
    status = status == LITRYN_OK ? litryn_authored_result_node(result, reuse->content, &content)
                                 : status;
    for (size_t i = 0; status == LITRYN_OK && i < content.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        litryn_authored_construct_info construct;
        litryn_authored_reference reference;
        litryn_authored_origin whole;
        litryn_authored_issue issue;
        status = litryn_authored_result_child(result, reuse->content, i, &child);
        if (status != LITRYN_OK ||
            litryn_authored_result_construct(result, child, &construct) != LITRYN_OK ||
            construct.core_form != LITRYN_AUTHORED_CORE_DOCUMENT)
        {
            continue;
        }
        status = litryn_authored_result_whole(result, child, &whole);
        if (status != LITRYN_OK || whole.source_entry != litryn_authored_result_main_entry(result))
        {
            continue;
        }
        if (litryn_authored_result_node(result, child, &info) != LITRYN_OK ||
            litryn_authored_result_reference(result, reuse->root, ++count, &reference) !=
                LITRYN_OK ||
            reference.kind != LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION ||
            !litryn_authored_handle_equal(reference.target, child) ||
            (count > 1 &&
             (litryn_authored_result_issue(result, reuse->root, conflicts++, &issue) != LITRYN_OK ||
              issue.domain != LITRYN_AUTHORED_ISSUE_LOWERING ||
              issue.code != LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT || !issue.has_origin ||
              issue.origin.start != whole.start || issue.origin.length != whole.length)))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        valid = status == LITRYN_OK && count == 1 && info.flags == 0;
    }
    return status != LITRYN_OK ||
                   (said.declaration_count == count && said.structurally_valid == valid &&
                    root.reference_count == count + 1 && root.issue_count == conflicts)
               ? status
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* What a child or an `entry` gives the node that holds it, added to `given`. */
static litryn_result add_given(const litryn_authored_result *result, litryn_authored_handle held,
                               bool entry, litryn_u32 *given)
{
    litryn_authored_node_info info;
    const litryn_result status = litryn_authored_result_node(result, held, &info);
    *given |= status == LITRYN_OK ? litryn_authored_flags_above(info.flags, entry) : 0;
    return status;
}

/* Whether every map is deep enough for the values it counts: one past them would read as another.
 */
static bool maps_hold_their_counts(const litryn_authored_reuse_result *reuse)
{
    const reuse_pv *const maps[] = {&reuse->forward_nodes, &reuse->forward_names, &reuse->catalog,
                                    &reuse->locators,      &reuse->parents,       &reuse->bodies};
    bool deep = true;
    for (size_t i = 0; i < sizeof(maps) / sizeof(maps[0]); ++i)
    {
        deep = deep && maps[i]->count <= pv_capacity(maps[i]->depth);
    }
    return deep;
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
        !litryn_source_id_is_valid(result->reuse->source.id) ||
        (result->reuse->node_holes >= LITRYN_REUSE_COMPACT_FLOOR &&
         result->reuse->node_holes > result->reuse->node_count / 2) ||
        result->reuse->node_holes > result->reuse->node_count ||
        result->reuse->node_count - result->reuse->node_holes < 2 ||
        result->reuse->node_count >= LITRYN_AUTHORED_INDEX_NONE ||
        result->reuse->forward_nodes.count != result->reuse->node_count ||
        result->reuse->forward_names.count != result->reuse->name_count ||
        !maps_hold_their_counts(result->reuse) ||
        result->reuse->catalog_node_capacity <
            result->reuse->node_count - result->reuse->node_holes ||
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
    size_t live = 0;
    size_t held = 0; /* Nodes whose children stand in a body, one body each. */
    size_t issues = 0;
    for (litryn_authored_handle handle = litryn_authored_handle_null();
         status == LITRYN_OK && litryn_authored_result_next_node(result, &handle);)
    {
        litryn_authored_node_info info;
        reuse_view *view;
        reuse_node *node;
        litryn_u32 given = 0;
        ++live;
        status = litryn_authored_result_node(result, handle, &info);
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_public_to_node_ref(reuse, handle, NULL, &view, &node);
            held += status == LITRYN_OK && node->children.start == REUSE_BODY_CHILDREN;
        }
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
                status = add_given(result, child, false, &given);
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
                status = add_given(result, entry.target, true, &given);
            }
        }
        if (status == LITRYN_OK &&
            !litryn_authored_flags_stand(info.flags, given, info.issue_count))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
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
            if (status == LITRYN_OK && !litryn_authored_result_origin_fits(result, &origin))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        for (size_t j = 0; status == LITRYN_OK && j < info.issue_count; ++j)
        {
            litryn_authored_issue issue;
            status = litryn_authored_result_issue(result, handle, j, &issue);
            ++issues;
        }
    }
    if (status == LITRYN_OK && issues != reuse->issue_count)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        size_t stored = 0; /* The nodes it says, and those of other files it only carries. */
        for (size_t i = 0; i < reuse->node_count; ++i)
        {
            const bool hole = !litryn_authored_reuse_node_live(result, i);
            stored += pv_get(&reuse->forward_nodes, i) != 0;
            live -= !hole;
            if ((hole && (parents[i] != 0 || i == reuse->root.index)) ||
                (!hole && i == reuse->root.index && parents[i] != 0) ||
                (!hole && i != reuse->root.index && parents[i] != 1))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
        }
        if (live != 0 || stored != reuse->node_count - reuse->node_holes)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    width = reuse->root_children == NULL ? 0 : reuse->root_children->source_width;
    for (size_t id = 0; status == LITRYN_OK && (id == 0 || id < reuse->bodies.count); ++id)
    {
        const reuse_body *body = id == 0 ? NULL : body_get(reuse, (litryn_u32)id);
        const bool file = body != NULL && body->group == 0;
        reuse_group_place place = {.entry = file ? body->entry : 0};
        if (body != NULL && !file)
        {
            status = litryn_reuse_query_group_base(reuse, body->group, &place);
        }
        if (status != LITRYN_OK || (id != 0 && body == NULL) ||
            (place.entry != 0 && viewed_book(reuse) == NULL))
        {
            continue; /* None, or one the result only carries. */
        }
        status =
            held == 0 && !file ? LITRYN_ERROR_INVALID_ARGUMENT : body_check(result, (litryn_u32)id);
        held -= !file;
    }
    if (status == LITRYN_OK && held != 0)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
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
            litryn_authored_result_reference(result, reuse->root, 0, &body) != LITRYN_OK ||
            body.kind != LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT ||
            !litryn_authored_handle_equal(body.target, reuse->content))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    status = status == LITRYN_OK ? check_declarations(result) : status;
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
    measurement.nodes = result->reuse->node_count - result->reuse->node_holes;
    measurement.names = result->reuse->name_count;
    for (litryn_authored_handle handle = litryn_authored_handle_null();
         litryn_authored_result_next_node(result, &handle);)
    {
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
    /* One for the document's own nodes, and one for each item of a body. */
    measurement.origin_groups = 1;
    for (size_t id = 0; id == 0 || id < result->reuse->bodies.count; ++id)
    {
        const reuse_rope *items = body_items(result->reuse, (litryn_u32)id);
        measurement.origin_groups += items == NULL ? 0 : items->item_count;
    }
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
        count += shared_sequence_node_count(rope->left);
        count += shared_sequence_node_count(rope->right);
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
    if (reuse->catalog_node_capacity < reuse->node_count - reuse->node_holes ||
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
    out_state->live_node_slots = reuse->node_count - reuse->node_holes;
    out_state->node_holes = reuse->node_holes;
    out_state->unused_node_slots = reuse->catalog_node_capacity - out_state->live_node_slots;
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
