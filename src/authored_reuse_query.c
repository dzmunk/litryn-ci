#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include <stdlib.h>
#include <string.h>

litryn_result litryn_reuse_query_lookup_node_ref(const litryn_authored_reuse_result *reuse,
                                                 reuse_ref ref, reuse_view **out_view,
                                                 reuse_node **out_node)
{
    reuse_view *view;
    const litryn_u32 slot = ref_slot(ref);
    if (ref == REUSE_REF_NONE || out_view == NULL || out_node == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    view = catalog_get(reuse, ref_page(ref));
    if (view == NULL || slot >= view->page->node_count || !bitmap_get(view->occupied_nodes, slot))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_view = view;
    *out_node = &page_nodes(view->page)[slot];
    return LITRYN_OK;
}

litryn_result litryn_reuse_query_public_to_node_ref(const litryn_authored_reuse_result *reuse,
                                                    litryn_authored_handle handle,
                                                    reuse_ref *out_ref, reuse_view **out_view,
                                                    reuse_node **out_node)
{
    reuse_ref ref;
    if (reuse == NULL || handle.index == LITRYN_AUTHORED_INDEX_NONE ||
        handle.index >= reuse->node_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    ref = pv_get(&reuse->forward_nodes, handle.index);
    if (ref == 0 || ref == REUSE_REF_NONE ||
        litryn_reuse_query_lookup_node_ref(reuse, ref, out_view, out_node) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (*out_view == NULL || (*out_view)->reverse_nodes[ref_slot(ref)] != handle.index)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (out_ref != NULL)
    {
        *out_ref = ref;
    }
    return LITRYN_OK;
}

litryn_result litryn_reuse_query_ref_to_public(const litryn_authored_reuse_result *reuse,
                                               reuse_ref ref, litryn_authored_handle *out)
{
    reuse_view *view;
    reuse_node *node;
    const litryn_u32 slot = ref_slot(ref);
    if (out == NULL || litryn_reuse_query_lookup_node_ref(reuse, ref, &view, &node) != LITRYN_OK ||
        view->reverse_nodes[slot] == LITRYN_AUTHORED_INDEX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)node;
    out->index = view->reverse_nodes[slot];
    return LITRYN_OK;
}

bool litryn_authored_result_has_locators(const litryn_authored_result *result)
{
    return result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF &&
           result->reuse != NULL;
}

litryn_result litryn_authored_locator_from_handle(const litryn_authored_result *result,
                                                  litryn_authored_handle handle,
                                                  litryn_authored_locator *out_locator)
{
    if (!litryn_authored_result_has_locators(result) || out_locator == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    reuse_ref ref;
    reuse_view *view;
    reuse_node *node;
    litryn_result status =
        litryn_reuse_query_public_to_node_ref(result->reuse, handle, &ref, &view, &node);
    if (status == LITRYN_OK)
    {
        *out_locator = (litryn_authored_locator){.domain = result->reuse->domain, .token = ref};
    }
    return status;
}

size_t litryn_authored_reuse_source_count(const litryn_authored_result *result)
{
    return result != NULL && result->reuse != NULL ? 1 : 0;
}

size_t litryn_authored_reuse_node_count(const litryn_authored_result *result)
{
    return result != NULL && result->reuse != NULL ? result->reuse->node_count : 0;
}

bool litryn_authored_reuse_node_live(const litryn_authored_result *result, size_t index)
{
    return result != NULL && result->reuse != NULL && index < result->reuse->node_count &&
           pv_get(&result->reuse->forward_nodes, index) != 0;
}

litryn_authored_handle litryn_authored_reuse_root(const litryn_authored_result *result)
{
    return result != NULL && result->reuse != NULL ? result->reuse->root
                                                   : litryn_authored_handle_null();
}

litryn_result litryn_authored_reuse_source(const litryn_authored_result *result, size_t index,
                                           litryn_authored_source_entry *out_entry)
{
    if (result == NULL || result->reuse == NULL || index != 0 || out_entry == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_entry = result->reuse->source;
    return LITRYN_OK;
}

litryn_result litryn_reuse_query_group_base(const litryn_authored_reuse_result *reuse,
                                            litryn_u32 group, litryn_u64 *out_key,
                                            reuse_rope_item *out_item, size_t *out_base)
{
    const litryn_u64 key = pv_get(&reuse->locators, group);
    const litryn_u64 parent = pv_get(&reuse->parents, group);
    const reuse_rope *sequence = reuse->root_children;
    size_t base = 0;
    reuse_rope_item item;
    size_t prefix;
    if (key == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (parent != 0)
    {
        /* A body item's group: found in the body of the root item holding it. */
        reuse_rope_item root;
        if (litryn_reuse_sequence_find_key(reuse->root_children, parent, &root, &prefix) !=
                LITRYN_OK ||
            root.body == NULL || !add_size(prefix, root.gap_before, &base) ||
            !add_size(base, root.body_start, &base))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        sequence = root.body;
    }
    if (litryn_reuse_sequence_find_key(sequence, key, &item, &prefix) != LITRYN_OK ||
        group < item.group || group - item.group >= item.group_count ||
        !add_size(base, prefix, &base) || !add_size(base, item.gap_before, &base))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_key = key;
    *out_item = item;
    *out_base = base;
    return LITRYN_OK;
}

static litryn_result expand_reuse_origin(const litryn_authored_reuse_result *reuse,
                                         reuse_origin origin, litryn_authored_origin *out_origin)
{
    size_t base = 0;
    size_t start;
    if (reuse == NULL || out_origin == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (origin.group != 0)
    {
        reuse_rope_item item;
        litryn_u64 key;
        if (litryn_reuse_query_group_base(reuse, origin.group, &key, &item, &base) != LITRYN_OK ||
            origin.relative_start > item.extent ||
            origin.length > item.extent - origin.relative_start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else if (origin.relative_start > reuse->source.length ||
             origin.length > reuse->source.length - origin.relative_start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!add_size(base, origin.relative_start, &start))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *out_origin = (litryn_authored_origin){
        .source_entry = 0,
        .start = start,
        .length = origin.length,
        .role = origin.role,
        .occurrence = origin.occurrence,
    };
    return LITRYN_OK;
}

/* The body sequence holding a REUSE_BODY_CHILDREN node's children (NULL: none). */
static litryn_result body_children(const litryn_authored_reuse_result *reuse,
                                   const reuse_view *view, const reuse_node *node,
                                   const reuse_rope **out)
{
    *out = NULL;
    if (!node->origins.count || node->origins.start >= view->page->origin_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u32 group = page_origins(view->page)[node->origins.start].group;
    const litryn_u64 key = pv_get(&reuse->locators, group);
    reuse_rope_item root;
    size_t prefix;
    if (!key || pv_get(&reuse->parents, group) ||
        litryn_reuse_sequence_find_key(reuse->root_children, key, &root, &prefix) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = root.body;
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_node(const litryn_authored_result *result,
                                         litryn_authored_handle handle,
                                         litryn_authored_node_info *out_info)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ref;
    if (result == NULL || result->reuse == NULL || out_info == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, handle, &ref, &view, &node) !=
            LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const reuse_rope *body = NULL;
    if (node->children.start == REUSE_BODY_CHILDREN &&
        body_children(result->reuse, view, node, &body) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_info->kind = node->kind;
    out_info->flags = node->flags;
    out_info->child_count =
        ref == result->reuse->content_ref
            ? result->reuse->root_children == NULL ? 0 : result->reuse->root_children->item_count
        : node->children.start == REUSE_BODY_CHILDREN ? body ? body->item_count : 0
                                                      : node->children.count;
    out_info->entry_count = node->entries.count;
    out_info->reference_count = node->references.count;
    out_info->origin_count = node->origins.count;
    out_info->issue_count = node->issues.count;
    return LITRYN_OK;
}

/* Reading a leaf skips only the descent. Resolve each child's reference in
 * the current result even when a whole leaf is shared with another result. */
static litryn_result sequence_child(const litryn_authored_result *result,
                                    litryn_authored_handle owner, const reuse_rope *sequence,
                                    size_t index, litryn_authored_child_reader *reader,
                                    litryn_authored_handle *out_child)
{
    const reuse_rope *leaf;
    size_t slot;
    if (litryn_reuse_sequence_leaf(sequence, index, &leaf, &slot, NULL) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (reader)
    {
        *reader = (litryn_authored_child_reader){.result = result,
                                                 .owner = owner,
                                                 .sequence = sequence,
                                                 .leaf = leaf,
                                                 .first = index - slot};
    }
    return litryn_reuse_query_ref_to_public(result->reuse, leaf->as.leaf.items[slot].child,
                                            out_child);
}

litryn_result litryn_authored_reuse_child(const litryn_authored_result *result,
                                          litryn_authored_handle owner, size_t index,
                                          litryn_authored_child_reader *reader,
                                          litryn_authored_handle *out_child)
{
    if (!result || !result->reuse || !out_child)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (reader && reader->result == result && litryn_authored_handle_equal(reader->owner, owner))
    {
        const reuse_rope *leaf = reader->leaf;
        if (index >= reader->first && index - reader->first < leaf->as.leaf.count)
        {
            const reuse_ref ref = leaf->as.leaf.items[index - reader->first].child;
            return litryn_reuse_query_ref_to_public(result->reuse, ref, out_child);
        }
        return sequence_child(result, owner, reader->sequence, index, reader, out_child);
    }
    reuse_view *view;
    reuse_node *node;
    reuse_ref owner_ref;
    if (litryn_reuse_query_public_to_node_ref(result->reuse, owner, &owner_ref, &view, &node) !=
        LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (owner_ref == result->reuse->content_ref || node->children.start == REUSE_BODY_CHILDREN)
    {
        const reuse_rope *body = result->reuse->root_children;
        if (owner_ref != result->reuse->content_ref &&
            body_children(result->reuse, view, node, &body) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return sequence_child(result, owner, body, index, reader, out_child);
    }
    if (index >= node->children.count || node->children.start + index >= view->page->child_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const reuse_ref target = page_children(view->page)[node->children.start + index];
    return litryn_reuse_query_ref_to_public(result->reuse, target, out_child);
}

litryn_result litryn_authored_reuse_entry(const litryn_authored_result *result,
                                          litryn_authored_handle owner, size_t index,
                                          litryn_authored_entry *out_entry)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    reuse_entry entry;
    if (result == NULL || result->reuse == NULL || out_entry == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, owner, &ignored, &view, &node) !=
            LITRYN_OK ||
        index >= node->entries.count || node->entries.start + index >= view->page->entry_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    entry = page_entries(view->page)[node->entries.start + index];
    out_entry->kind = entry.kind;
    return litryn_reuse_query_ref_to_public(result->reuse, entry.target, &out_entry->target);
}

litryn_result litryn_authored_reuse_reference(const litryn_authored_result *result,
                                              litryn_authored_handle owner, size_t index,
                                              litryn_authored_reference *out_reference)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    reuse_reference reference;
    if (result == NULL || result->reuse == NULL || out_reference == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, owner, &ignored, &view, &node) !=
            LITRYN_OK ||
        index >= node->references.count ||
        node->references.start + index >= view->page->reference_count_records)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    reference = page_references(view->page)[node->references.start + index];
    out_reference->kind = reference.kind;
    return litryn_reuse_query_ref_to_public(result->reuse, reference.target,
                                            &out_reference->target);
}

litryn_result litryn_authored_reuse_origin(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t index,
                                           litryn_authored_origin *out_origin)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_origin == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, owner, &ignored, &view, &node) !=
            LITRYN_OK ||
        index >= node->origins.count || node->origins.start + index >= view->page->origin_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return expand_reuse_origin(result->reuse, page_origins(view->page)[node->origins.start + index],
                               out_origin);
}

litryn_result litryn_authored_reuse_issue(const litryn_authored_result *result,
                                          litryn_authored_handle owner, size_t index,
                                          litryn_authored_issue *out_issue)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    reuse_issue issue;
    if (result == NULL || result->reuse == NULL || out_issue == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, owner, &ignored, &view, &node) !=
            LITRYN_OK ||
        index >= node->issues.count || node->issues.start + index >= view->page->issue_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    issue = page_issues(view->page)[node->issues.start + index];
    out_issue->domain = issue.domain;
    out_issue->code = issue.code;
    out_issue->has_origin = issue.origin != LITRYN_AUTHORED_INDEX_NONE;
    out_issue->origin = (litryn_authored_origin){0};
    return !out_issue->has_origin
               ? LITRYN_OK
               : expand_reuse_origin(result->reuse, page_origins(view->page)[issue.origin],
                                     &out_issue->origin);
}

static litryn_result fragment_count(const litryn_authored_result *result,
                                    litryn_authored_handle handle, litryn_authored_kind kind,
                                    size_t *out_count)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_count == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, handle, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->kind != kind)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)view;
    *out_count = node->payload.fragments.fragments_count;
    return LITRYN_OK;
}

static litryn_result fragment_get(const litryn_authored_result *result,
                                  litryn_authored_handle handle, litryn_authored_kind kind,
                                  size_t index, bool string, void *out_fragment)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    reuse_fragment fragment;
    litryn_authored_origin primary;
    litryn_authored_origin secondary = {0};
    if (result == NULL || result->reuse == NULL || out_fragment == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, handle, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->kind != kind || index >= node->payload.fragments.fragments_count ||
        node->payload.fragments.fragments_start + index >= view->page->fragment_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    fragment = page_fragments(view->page)[node->payload.fragments.fragments_start + index];
    if (fragment.primary_origin >= view->page->origin_count ||
        expand_reuse_origin(result->reuse, page_origins(view->page)[fragment.primary_origin],
                            &primary) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (fragment.secondary_origin != LITRYN_AUTHORED_INDEX_NONE &&
        (fragment.secondary_origin >= view->page->origin_count ||
         expand_reuse_origin(result->reuse, page_origins(view->page)[fragment.secondary_origin],
                             &secondary) != LITRYN_OK))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (string)
    {
        litryn_authored_string_fragment *out = out_fragment;
        *out = (litryn_authored_string_fragment){
            .kind = (litryn_authored_string_fragment_kind)fragment.kind,
            .value = fragment.value,
            .origin = primary,
            .has_secondary_origin = fragment.secondary_origin != LITRYN_AUTHORED_INDEX_NONE,
            .secondary_origin = secondary,
        };
    }
    else
    {
        litryn_authored_text_fragment *out = out_fragment;
        *out = (litryn_authored_text_fragment){
            .kind = (litryn_authored_text_fragment_kind)fragment.kind,
            .value = fragment.value,
            .origin = primary,
            .has_secondary_origin = fragment.secondary_origin != LITRYN_AUTHORED_INDEX_NONE,
            .secondary_origin = secondary,
        };
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_text_fragment_count(const litryn_authored_result *result,
                                                        litryn_authored_handle text,
                                                        size_t *out_count)
{
    return fragment_count(result, text, LITRYN_AUTHORED_TEXT, out_count);
}

litryn_result litryn_authored_reuse_text_fragment(const litryn_authored_result *result,
                                                  litryn_authored_handle text, size_t index,
                                                  litryn_authored_text_fragment *out_fragment)
{
    return fragment_get(result, text, LITRYN_AUTHORED_TEXT, index, false, out_fragment);
}

litryn_result litryn_authored_reuse_string_fragment_count(const litryn_authored_result *result,
                                                          litryn_authored_handle string,
                                                          size_t *out_count)
{
    return fragment_count(result, string, LITRYN_AUTHORED_STRING_LITERAL, out_count);
}

litryn_result litryn_authored_reuse_string_fragment(const litryn_authored_result *result,
                                                    litryn_authored_handle string, size_t index,
                                                    litryn_authored_string_fragment *out_fragment)
{
    return fragment_get(result, string, LITRYN_AUTHORED_STRING_LITERAL, index, true, out_fragment);
}

litryn_result litryn_authored_reuse_configuration(const litryn_authored_result *result,
                                                  litryn_authored_handle document,
                                                  litryn_authored_configuration_info *out_info)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_info == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, document, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->kind != LITRYN_AUTHORED_DOCUMENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)view;
    *out_info = node->payload.configuration;
    return LITRYN_OK;
}

static litryn_result public_name_to_ref(const litryn_authored_reuse_result *reuse,
                                        litryn_authored_name name, reuse_view **out_view,
                                        reuse_name **out_name)
{
    reuse_ref ref;
    reuse_view *view;
    litryn_u32 slot;
    if (reuse == NULL || out_view == NULL || out_name == NULL ||
        name.index == LITRYN_AUTHORED_INDEX_NONE || name.index >= reuse->name_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    ref = pv_get(&reuse->forward_names, name.index);
    if (ref == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    view = catalog_get(reuse, ref_page(ref));
    if (view == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    slot = ref_slot(ref);
    if (slot >= view->page->name_count || !bitmap_get(view->occupied_names, slot) ||
        view->reverse_names[slot] != name.index)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_view = view;
    *out_name = &page_names(view->page)[slot];
    return LITRYN_OK;
}

static litryn_result local_name_to_public(const litryn_authored_reuse_result *reuse,
                                          reuse_view *view, litryn_u32 local,
                                          litryn_authored_name *out_name)
{
    if (reuse == NULL || view == NULL || out_name == NULL || local >= view->page->name_count ||
        !bitmap_get(view->occupied_names, local) ||
        view->reverse_names[local] == LITRYN_AUTHORED_INDEX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_name->index = view->reverse_names[local];
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_name(const litryn_authored_result *result,
                                         litryn_authored_handle handle,
                                         litryn_authored_name *out_name)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    litryn_u32 local = LITRYN_AUTHORED_INDEX_NONE;
    if (result == NULL || result->reuse == NULL || out_name == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, handle, &ignored, &view, &node) !=
            LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    switch (node->payload_family)
    {
        case LITRYN_AUTHORED_PAYLOAD_CONSTRUCT:
            local = node->payload.construct.name;
            break;
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
            local = node->payload.named.name;
            break;
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return local_name_to_public(result->reuse, view, local, out_name);
}

litryn_result litryn_authored_reuse_name_segment_count(const litryn_authored_result *result,
                                                       litryn_authored_name name, size_t *out_count)
{
    reuse_view *view;
    reuse_name *stored;
    if (result == NULL || result->reuse == NULL || out_count == NULL ||
        public_name_to_ref(result->reuse, name, &view, &stored) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)view;
    *out_count = stored->segments.count;
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_name_segment(const litryn_authored_result *result,
                                                 litryn_authored_name name, size_t index,
                                                 litryn_authored_origin *out_origin)
{
    reuse_view *view;
    reuse_name *stored;
    reuse_name_segment segment;
    if (result == NULL || result->reuse == NULL || out_origin == NULL ||
        public_name_to_ref(result->reuse, name, &view, &stored) != LITRYN_OK ||
        index >= stored->segments.count ||
        stored->segments.start + index >= view->page->name_segment_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    segment = page_name_segments(view->page)[stored->segments.start + index];
    if (segment.origin >= view->page->origin_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return expand_reuse_origin(result->reuse, page_origins(view->page)[segment.origin], out_origin);
}

litryn_result litryn_authored_reuse_lua(const litryn_authored_result *result,
                                        litryn_authored_handle raw,
                                        litryn_authored_lua_info *out_info)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_info == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, raw, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_LUA)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_info->complete = node->payload.lua.complete;
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_construct(const litryn_authored_result *result,
                                              litryn_authored_handle construct,
                                              litryn_authored_construct_info *out_info)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_info == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, construct, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_CONSTRUCT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_info->has_name = node->payload.construct.name != LITRYN_AUTHORED_INDEX_NONE;
    out_info->name = (litryn_authored_name){LITRYN_AUTHORED_INDEX_NONE};
    out_info->core_form = node->payload.construct.core_form;
    out_info->complete = node->payload.construct.complete;
    return !out_info->has_name
               ? LITRYN_OK
               : local_name_to_public(result->reuse, view, node->payload.construct.name,
                                      &out_info->name);
}

litryn_result litryn_authored_reuse_number(const litryn_authored_result *result,
                                           litryn_authored_handle number,
                                           litryn_authored_number_info *out_info)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_info == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, number, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_NUMBER)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)view;
    *out_info = node->payload.number.info;
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_scalar(const litryn_authored_result *result,
                                           litryn_authored_handle scalar, litryn_u32 *out_value)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_value == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, scalar, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_SCALAR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)view;
    *out_value = node->payload.scalar.value;
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_operator(const litryn_authored_result *result,
                                             litryn_authored_handle expression,
                                             litryn_authored_operator *out_operator)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_operator == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, expression, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_EXPRESSION)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)view;
    *out_operator = node->payload.expression.operator_kind;
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_missing(const litryn_authored_result *result,
                                            litryn_authored_handle missing,
                                            litryn_authored_missing_kind *out_kind,
                                            bool *out_has_expected_byte,
                                            unsigned char *out_expected_byte)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_kind == NULL ||
        out_has_expected_byte == NULL || out_expected_byte == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, missing, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_MISSING)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)view;
    *out_kind = node->payload.missing.kind;
    *out_has_expected_byte = node->payload.missing.has_expected_byte;
    *out_expected_byte = node->payload.missing.expected_byte;
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_invalid(const litryn_authored_result *result,
                                            litryn_authored_handle invalid,
                                            litryn_authored_invalid_kind *out_kind)
{
    reuse_view *view;
    reuse_node *node;
    reuse_ref ignored;
    if (result == NULL || result->reuse == NULL || out_kind == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, invalid, &ignored, &view, &node) !=
            LITRYN_OK ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_INVALID)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)view;
    *out_kind = node->payload.invalid.kind;
    return LITRYN_OK;
}

/* The immutable root sequence is also the sidecar's source-to-owner index.
 * Two ordinal binary searches use logarithmic prefix queries; no suffix walk. */
litryn_result litryn_authored_reuse_body_span(const litryn_authored_result *result, size_t start,
                                              size_t length, size_t *out_root, size_t *out_first,
                                              size_t *out_count, size_t *out_start, size_t *out_end,
                                              bool *out_found)
{
    if (result == NULL || result->reuse == NULL || out_root == NULL || out_first == NULL ||
        out_count == NULL || out_start == NULL || out_end == NULL || out_found == NULL ||
        start > result->reuse->source.length || length > result->reuse->source.length - start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_found = false;
    const litryn_authored_reuse_result *reuse = result->reuse;
    if (reuse->root_children == NULL)
    {
        return LITRYN_OK;
    }
    const size_t end = start + length;
    reuse_rope_cursor cursor;
    reuse_rope_item item;
    size_t at = 0;
    size_t index = 0;
    litryn_result status = litryn_reuse_sequence_cursor_init(reuse->root_children, &cursor);
    while (status == LITRYN_OK && litryn_reuse_sequence_cursor_next(&cursor, &item) == LITRYN_OK)
    {
        const size_t item_start = at + item.gap_before;
        const size_t item_end = item_start + item.extent;
        if (start < item_end || (start == item_end && end == start))
        {
            if (start < item_start || end > item_end || item.body == NULL)
            {
                return LITRYN_OK;
            }
            /* The body items from the last one starting at or before the change to the first
             * ending at or after it: a change in the gap between two takes both. Item k's gap
             * starts at the width before it, and it ends where item k + 1's gap starts. */
            const size_t base = item_start + item.body_start;
            const size_t width = item.body->source_width;
            if (start < base || end - base > width)
            {
                return LITRYN_OK;
            }
            size_t first = litryn_reuse_sequence_count_starting(item.body, start - base, false);
            const size_t ending = litryn_reuse_sequence_count_starting(item.body, end - base, true);
            reuse_rope_item paragraph;
            size_t first_start = 0;
            size_t last_end = 0;
            status = first
                         ? litryn_reuse_sequence_get(item.body, first - 1, &paragraph, &first_start)
                         : LITRYN_OK;
            if (status != LITRYN_OK || !first)
            {
                return status;
            }
            --first;
            first_start += base + paragraph.gap_before;
            if (first_start > start)
            {
                /* The change lies in its gap: the item before it starts before the change. */
                if (!first)
                {
                    return LITRYN_OK;
                }
                --first;
                status = litryn_reuse_sequence_get(item.body, first, &paragraph, &first_start);
                first_start += base + paragraph.gap_before;
            }
            /* The first item ending at or after `end`: the one before the first whose gap starts
             * at or after it, else the last. */
            const size_t last = ending ? ending - 1 : 0;
            if (status == LITRYN_OK && last + 1 < item.body->item_count)
            {
                status = litryn_reuse_sequence_get(item.body, last + 1, &paragraph, &last_end);
                last_end += base;
            }
            else
            {
                last_end = base + width;
            }
            if (status != LITRYN_OK || last < first || first_start > start || last_end < end)
            {
                return status;
            }
            *out_root = index;
            *out_first = first;
            *out_count = last - first + 1;
            *out_start = first_start;
            *out_end = last_end;
            *out_found = true;
            return LITRYN_OK;
        }
        at = item_end;
        ++index;
    }
    return status;
}

litryn_result litryn_authored_reuse_select(const litryn_authored_result *result, size_t start,
                                           size_t length, size_t *first, size_t *count, bool *safe,
                                           size_t *visits)
{
    if (result == NULL || result->reuse == NULL || first == NULL || count == NULL || safe == NULL ||
        visits == NULL || start > result->reuse->source.length ||
        length > result->reuse->source.length - start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_reuse_result *reuse = result->reuse;
    const size_t total = reuse->root_children == NULL ? 0 : reuse->root_children->item_count;
    size_t bounds[2];
    *safe = true;
    if (reuse->configuration_ref != REUSE_REF_NONE)
    {
        litryn_authored_handle declaration;
        litryn_authored_origin origin;
        litryn_result status =
            litryn_reuse_query_ref_to_public(reuse, reuse->configuration_ref, &declaration);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_origin(result, declaration, 0, &origin);
        }
        ++*visits;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (start < origin.start + origin.length && origin.start < start + length)
        {
            *safe = false;
        }
    }
    for (size_t b = 0; b < 2; ++b)
    {
        size_t lo = 0;
        size_t hi = total;
        const size_t position = b == 0 ? start : start + length;
        while (lo < hi)
        {
            size_t middle = lo + (hi - lo) / 2;
            size_t prefix;
            reuse_rope_item item;
            if (litryn_reuse_sequence_get(reuse->root_children, middle, &item, &prefix) !=
                LITRYN_OK)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            ++*visits;
            if (prefix + item.gap_before < position)
            {
                lo = middle + 1;
            }
            else
            {
                hi = middle;
            }
        }
        bounds[b] = lo;
    }
    if (bounds[0] > 0)
    {
        reuse_rope_item item;
        size_t prefix;
        if (litryn_reuse_sequence_get(reuse->root_children, bounds[0] - 1, &item, &prefix) !=
            LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++*visits;
        const size_t end = prefix + item.gap_before + item.extent;
        if (end > start || (end == start && item.subtree_issues))
        {
            *safe = false;
        }
    }
    if (bounds[1] < total)
    {
        reuse_rope_item item;
        size_t prefix;
        if (litryn_reuse_sequence_get(reuse->root_children, bounds[1], &item, &prefix) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++*visits;
        if (prefix + item.gap_before == start + length && item.subtree_issues)
        {
            *safe = false;
        }
    }
    if (bounds[1] > bounds[0])
    {
        reuse_rope_item item;
        size_t prefix;
        if (litryn_reuse_sequence_get(reuse->root_children, bounds[1] - 1, &item, &prefix) !=
            LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++*visits;
        if (prefix + item.gap_before + item.extent > start + length)
        {
            *safe = false;
        }
    }
    *first = bounds[0];
    *count = bounds[1] - bounds[0];
    return LITRYN_OK;
}

litryn_result litryn_reuse_query_collect_subtree(const litryn_authored_reuse_result *reuse,
                                                 reuse_ref root, litryn_vector *nodes,
                                                 litryn_vector *names)
{
    litryn_vector stack;
    litryn_result status =
        litryn_vector_init(&stack, reuse->domain->allocator, sizeof(reuse_ref), alignof(reuse_ref));
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_vector_append(&stack, &root, 1);
    while (status == LITRYN_OK && stack.length != 0)
    {
        reuse_ref ref = ((reuse_ref *)stack.data)[--stack.length];
        reuse_view *view;
        reuse_node *node;
        litryn_u32 local_name = LITRYN_AUTHORED_INDEX_NONE;
        status = litryn_reuse_query_lookup_node_ref(reuse, ref, &view, &node);
        if (status != LITRYN_OK)
        {
            break;
        }
        status = litryn_vector_append(nodes, &ref, 1);
        if (node->payload_family == LITRYN_AUTHORED_PAYLOAD_CONSTRUCT)
        {
            local_name = node->payload.construct.name;
        }
        else if (node->payload_family == LITRYN_AUTHORED_PAYLOAD_BINDING ||
                 node->payload_family == LITRYN_AUTHORED_PAYLOAD_NAMED)
        {
            local_name = node->payload.named.name;
        }
        if (status == LITRYN_OK && local_name != LITRYN_AUTHORED_INDEX_NONE)
        {
            reuse_ref name_ref = make_ref(view->page->id, local_name);
            status = litryn_vector_append(names, &name_ref, 1);
        }
        const reuse_rope *body = NULL;
        reuse_rope_cursor cursor;
        reuse_rope_item item;
        if (node->children.start == REUSE_BODY_CHILDREN)
        {
            status = body_children(reuse, view, node, &body);
            status =
                status == LITRYN_OK ? litryn_reuse_sequence_cursor_init(body, &cursor) : status;
        }
        while (status == LITRYN_OK && body &&
               litryn_reuse_sequence_cursor_next(&cursor, &item) == LITRYN_OK)
        {
            status = litryn_vector_append(&stack, &item.child, 1);
        }
        for (size_t i = 0; status == LITRYN_OK && !body && i < node->children.count; ++i)
        {
            reuse_ref target = page_children(view->page)[node->children.start + i];
            status = litryn_vector_append(&stack, &target, 1);
        }
        for (size_t i = 0; status == LITRYN_OK && i < node->entries.count; ++i)
        {
            reuse_ref target = page_entries(view->page)[node->entries.start + i].target;
            status = litryn_vector_append(&stack, &target, 1);
        }
    }
    litryn_vector_destroy(&stack);
    return status;
}
