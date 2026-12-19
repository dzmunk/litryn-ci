#include "authored_reuse_store.h"
#include "authored_reuse_sequence.h"
#include <stdlib.h>
#include <string.h>

litryn_result litryn_reuse_store_domain_create(litryn_allocator allocator, reuse_domain **out)
{
    reuse_domain *domain = NULL;
    litryn_result status;
    if (out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_allocate(allocator, sizeof(*domain), alignof(reuse_domain), (void **)&domain);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *domain = (reuse_domain){0};
    domain->allocator = allocator;
    domain->reference_count = 1;
    domain->next_page_id = 1;
    domain->next_group_id = 1;
    domain->order_stride = REUSE_DEFAULT_ORDER_STRIDE;
    *out = domain;
    return LITRYN_OK;
}

static bool domain_retain(reuse_domain *domain)
{
    if (domain == NULL || domain->reference_count == SIZE_MAX || !retain_permitted(domain))
    {
        return false;
    }
    ++domain->reference_count;
    return true;
}

void litryn_reuse_store_domain_release(reuse_domain *domain)
{
    litryn_allocator allocator;
    if (domain == NULL || --domain->reference_count != 0)
    {
        return;
    }
    allocator = domain->allocator;
    litryn_deallocate(allocator, domain, sizeof(*domain), alignof(reuse_domain));
}

static bool page_retain(reuse_page *page)
{
    if (page == NULL || page->reference_count == SIZE_MAX || !retain_permitted(page->domain))
    {
        return false;
    }
    ++page->reference_count;
    ++page->domain->retain_calls;
    return true;
}

void litryn_reuse_store_page_release(reuse_page *page)
{
    reuse_domain *domain;
    size_t size;
    if (page == NULL)
    {
        return;
    }
    ++page->domain->ownership_release_calls;
    if (--page->reference_count != 0)
    {
        return;
    }
    domain = page->domain;
    size = page->allocation_size;
    ++domain->pages_reclaimed;
    reuse_deallocate(domain, page, size);
}

static bool view_retain(reuse_view *view)
{
    if (view == NULL || view->reference_count == SIZE_MAX || !retain_permitted(view->domain))
    {
        return false;
    }
    ++view->reference_count;
    ++view->domain->retain_calls;
    return true;
}

static void view_release(reuse_view *view)
{
    reuse_domain *domain;
    if (view == NULL)
    {
        return;
    }
    ++view->domain->ownership_release_calls;
    if (--view->reference_count != 0)
    {
        return;
    }
    domain = view->domain;
    litryn_reuse_store_page_release(view->page);
    reuse_deallocate(domain, view, sizeof(*view));
}

static litryn_result view_create(reuse_page *page, reuse_view **out)
{
    reuse_view *view = NULL;
    litryn_result status;
    if (page == NULL || out == NULL || !page_retain(page))
    {
        return LITRYN_ERROR_LIMIT;
    }
    status = reuse_allocate(page->domain, sizeof(*view), (void **)&view);
    if (status != LITRYN_OK)
    {
        litryn_reuse_store_page_release(page);
        return status;
    }
    *view = (reuse_view){0};
    view->domain = page->domain;
    view->reference_count = 1;
    view->page = page;
    for (size_t i = 0; i < REUSE_PAGE_NODE_CAPACITY; ++i)
    {
        view->reverse_nodes[i] = LITRYN_AUTHORED_INDEX_NONE;
        view->reverse_names[i] = LITRYN_AUTHORED_INDEX_NONE;
    }
    *out = view;
    return LITRYN_OK;
}

static bool pv_value_retain(reuse_pv_kind kind, litryn_u64 value)
{
    if (kind == REUSE_PV_CATALOG && value != 0)
    {
        return view_retain((reuse_view *)(uintptr_t)value);
    }
    return true;
}

/* Small map-loop primitives remain local and inline: an extra dispatch at
 * every catalog slot changes bulk-removal cost after translation-unit splits. */
static inline void pv_value_release(reuse_pv_kind kind, litryn_u64 value)
{
    if (kind == REUSE_PV_CATALOG && value != 0)
    {
        view_release((reuse_view *)(uintptr_t)value);
    }
}

static bool pv_node_retain(reuse_pv_node *node)
{
    if (node == NULL || node->reference_count == SIZE_MAX || !retain_permitted(node->domain))
    {
        return false;
    }
    ++node->reference_count;
    ++node->domain->retain_calls;
    return true;
}

static void pv_node_release(reuse_pv_node *node, reuse_pv_kind kind)
{
    reuse_domain *domain;
    if (node == NULL)
    {
        return;
    }
    ++node->domain->ownership_release_calls;
    if (--node->reference_count != 0)
    {
        return;
    }
    domain = node->domain;
    if (node->leaf)
    {
        for (size_t i = 0; i < REUSE_PV_FANOUT; ++i)
        {
            pv_value_release(kind, node->as.values[i]);
        }
    }
    else
    {
        for (size_t i = 0; i < REUSE_PV_FANOUT; ++i)
        {
            pv_node_release(node->as.children[i], kind);
        }
    }
    reuse_deallocate(domain, node, sizeof(*node));
}

static inline litryn_result pv_node_create(reuse_domain *domain, bool leaf, reuse_pv_node **out)
{
    reuse_pv_node *node = NULL;
    litryn_result status = reuse_allocate(domain, sizeof(*node), (void **)&node);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *node = (reuse_pv_node){0};
    node->domain = domain;
    node->reference_count = 1;
    node->leaf = leaf;
    *out = node;
    return LITRYN_OK;
}

static litryn_result pv_clone_set(reuse_domain *domain, reuse_pv_node *old, unsigned depth,
                                  size_t index, litryn_u64 value, reuse_pv_kind kind,
                                  reuse_pv_node **out, size_t *paths)
{
    reuse_pv_node *node = NULL;
    litryn_result status = pv_node_create(domain, depth == 0, &node);
    if (status != LITRYN_OK)
    {
        return status;
    }
    ++*paths;
    if (old != NULL)
    {
        if (depth == 0)
        {
            for (size_t i = 0; i < REUSE_PV_FANOUT; ++i)
            {
                if (!pv_value_retain(kind, old->as.values[i]))
                {
                    pv_node_release(node, kind);
                    return LITRYN_ERROR_LIMIT;
                }
                node->as.values[i] = old->as.values[i];
            }
        }
        else
        {
            for (size_t i = 0; i < REUSE_PV_FANOUT; ++i)
            {
                if (old->as.children[i] != NULL && !pv_node_retain(old->as.children[i]))
                {
                    pv_node_release(node, kind);
                    return LITRYN_ERROR_LIMIT;
                }
                node->as.children[i] = old->as.children[i];
            }
        }
    }
    if (depth == 0)
    {
        const size_t slot = index % REUSE_PV_FANOUT;
        if (!pv_value_retain(kind, value))
        {
            pv_node_release(node, kind);
            return LITRYN_ERROR_LIMIT;
        }
        pv_value_release(kind, node->as.values[slot]);
        node->as.values[slot] = value;
    }
    else
    {
        const size_t child_capacity = pv_capacity(depth - 1);
        const size_t slot = index / child_capacity;
        reuse_pv_node *child = NULL;
        status = pv_clone_set(domain, old == NULL ? NULL : old->as.children[slot], depth - 1,
                              index % child_capacity, value, kind, &child, paths);
        if (status != LITRYN_OK)
        {
            pv_node_release(node, kind);
            return status;
        }
        pv_node_release(node->as.children[slot], kind);
        node->as.children[slot] = child;
    }
    if (depth == 0)
    {
        bool empty = true;
        for (size_t i = 0; i < REUSE_PV_FANOUT; ++i)
        {
            empty = empty && node->as.values[i] == 0;
        }
        if (empty)
        {
            pv_node_release(node, kind);
            node = NULL;
        }
    }
    else
    {
        bool empty = true;
        for (size_t i = 0; i < REUSE_PV_FANOUT; ++i)
        {
            empty = empty && node->as.children[i] == NULL;
        }
        if (empty)
        {
            pv_node_release(node, kind);
            node = NULL;
        }
    }
    *out = node;
    return LITRYN_OK;
}

static litryn_result pv_set(reuse_domain *domain, const reuse_pv *old, size_t index,
                            litryn_u64 value, size_t new_count, reuse_pv *out, size_t *paths)
{
    reuse_pv expanded = *old;
    reuse_pv_node *root = NULL;
    litryn_result status;
    if (new_count == 0 || index >= new_count || new_count > LITRYN_AUTHORED_INDEX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (new_count > pv_capacity(expanded.depth))
    {
        status = pv_node_create(domain, false, &root);
        if (status != LITRYN_OK || (expanded.root != NULL && !pv_node_retain(expanded.root)))
        {
            if (status == LITRYN_OK)
            {
                pv_node_release(root, old->kind);
                status = LITRYN_ERROR_LIMIT;
            }
            if (expanded.root != old->root)
            {
                pv_node_release(expanded.root, old->kind);
            }
            return status != LITRYN_OK ? status : LITRYN_ERROR_LIMIT;
        }
        root->as.children[0] = expanded.root;
        if (expanded.root != old->root)
        {
            pv_node_release(expanded.root, old->kind);
        }
        expanded.root = root;
        ++expanded.depth;
        ++*paths;
    }
    status =
        pv_clone_set(domain, expanded.root, expanded.depth, index, value, old->kind, &root, paths);
    if (expanded.root != old->root)
    {
        pv_node_release(expanded.root, old->kind);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out = (reuse_pv){
        .root = root,
        .count = new_count,
        .depth = expanded.depth,
        .kind = old->kind,
    };
    return LITRYN_OK;
}

void litryn_reuse_store_pv_destroy(reuse_pv *vector)
{
    if (vector == NULL)
    {
        return;
    }
    pv_node_release(vector->root, vector->kind);
    *vector = (reuse_pv){0};
}

static litryn_result pv_share(const reuse_pv *source, reuse_pv *out)
{
    if (source == NULL || out == NULL || (source->root != NULL && !pv_node_retain(source->root)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = *source;
    return LITRYN_OK;
}

static litryn_result pv_build_level(reuse_domain *domain, const litryn_u64 *values, size_t count,
                                    unsigned depth, reuse_pv_kind kind, reuse_pv_node **out)
{
    reuse_pv_node *node = NULL;
    litryn_result status = pv_node_create(domain, depth == 0, &node);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (depth == 0)
    {
        for (size_t i = 0; i < count; ++i)
        {
            if (!pv_value_retain(kind, values[i]))
            {
                pv_node_release(node, kind);
                return LITRYN_ERROR_LIMIT;
            }
            node->as.values[i] = values[i];
        }
    }
    else
    {
        const size_t child_capacity = pv_capacity(depth - 1);
        for (size_t i = 0; i < REUSE_PV_FANOUT && i * child_capacity < count; ++i)
        {
            const size_t offset = i * child_capacity;
            const size_t remaining = count - offset;
            status = pv_build_level(domain, values + offset,
                                    remaining < child_capacity ? remaining : child_capacity,
                                    depth - 1, kind, &node->as.children[i]);
            if (status != LITRYN_OK)
            {
                pv_node_release(node, kind);
                return status;
            }
        }
    }
    *out = node;
    return LITRYN_OK;
}

litryn_result litryn_reuse_store_pv_build(reuse_domain *domain, const litryn_u64 *values,
                                          size_t count, reuse_pv_kind kind, reuse_pv *out)
{
    unsigned depth = 0;
    litryn_result status;
    if (out == NULL || (count != 0 && values == NULL) || count >= LITRYN_AUTHORED_INDEX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (reuse_pv){
        .root = NULL,
        .count = count,
        .depth = 0,
        .kind = kind,
    };
    if (count == 0)
    {
        return LITRYN_OK;
    }
    while (count > pv_capacity(depth))
    {
        ++depth;
    }
    status = pv_build_level(domain, values, count, depth, kind, &out->root);
    if (status == LITRYN_OK)
    {
        out->depth = depth;
    }
    return status;
}

static void bitmap_set(litryn_u64 bits[2], litryn_u32 slot, bool value)
{
    const litryn_u64 mask = UINT64_C(1) << (slot % 64);
    if (value)
    {
        bits[slot / 64] |= mask;
    }
    else
    {
        bits[slot / 64] &= ~mask;
    }
}

litryn_result litryn_reuse_store_build_catalog(reuse_domain *domain, reuse_page *const *pages,
                                               size_t page_count, const reuse_ref *node_forward,
                                               size_t node_count, const reuse_ref *name_forward,
                                               size_t name_count, reuse_pv *out,
                                               litryn_authored_reuse_measurement *measurement)
{
    litryn_u64 *values = NULL;
    reuse_view **views = NULL;
    size_t values_bytes;
    size_t views_bytes;
    size_t catalog_count = domain->next_page_id;
    litryn_result status;
    if ((page_count != 0 && pages == NULL) || (node_count != 0 && node_forward == NULL) ||
        (name_count != 0 && name_forward == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!multiply_size(catalog_count, sizeof(*values), &values_bytes) ||
        !multiply_size(catalog_count, sizeof(*views), &views_bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status =
        litryn_allocate(domain->allocator, values_bytes, alignof(litryn_u64), (void **)&values);
    if (status == LITRYN_OK)
    {
        status =
            litryn_allocate(domain->allocator, views_bytes, alignof(reuse_view *), (void **)&views);
    }
    if (status != LITRYN_OK || (values_bytes != 0 && values == NULL) ||
        (views_bytes != 0 && views == NULL))
    {
        litryn_deallocate(domain->allocator, values, values_bytes, alignof(litryn_u64));
        litryn_deallocate(domain->allocator, views, views_bytes, alignof(reuse_view *));
        return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    }
    if (values_bytes != 0)
    {
        memset(values, 0, values_bytes);
    }
    if (views_bytes != 0)
    {
        memset(views, 0, views_bytes);
    }
    for (size_t i = 0; status == LITRYN_OK && i < page_count; ++i)
    {
        reuse_page *page = pages[i];
        status = view_create(page, &views[page->id]);
        if (status == LITRYN_OK)
        {
            values[page->id] = (litryn_u64)(uintptr_t)views[page->id];
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < node_count; ++i)
    {
        const reuse_ref ref = node_forward[i];
        reuse_view *view = ref_page(ref) < catalog_count ? views[ref_page(ref)] : NULL;
        if (view == NULL || ref_slot(ref) >= view->page->node_count ||
            view->reverse_nodes[ref_slot(ref)] != LITRYN_AUTHORED_INDEX_NONE)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        bitmap_set(view->occupied_nodes, ref_slot(ref), true);
        view->reverse_nodes[ref_slot(ref)] = (litryn_u32)i;
    }
    for (size_t i = 0; status == LITRYN_OK && i < name_count; ++i)
    {
        const reuse_ref ref = name_forward[i];
        reuse_view *view = ref_page(ref) < catalog_count ? views[ref_page(ref)] : NULL;
        if (view == NULL || ref_slot(ref) >= view->page->name_count ||
            view->reverse_names[ref_slot(ref)] != LITRYN_AUTHORED_INDEX_NONE)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        bitmap_set(view->occupied_names, ref_slot(ref), true);
        view->reverse_names[ref_slot(ref)] = (litryn_u32)i;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_pv_build(domain, values, catalog_count, REUSE_PV_CATALOG, out);
    }
    for (size_t i = 0; i < catalog_count; ++i)
    {
        view_release(views[i]);
    }
    litryn_deallocate(domain->allocator, views, views_bytes, alignof(reuse_view *));
    litryn_deallocate(domain->allocator, values, values_bytes, alignof(litryn_u64));
    if (status == LITRYN_OK && measurement != NULL)
    {
        metric_add(&measurement->mapping_entries_changed, node_count + name_count);
    }
    return status;
}

litryn_result litryn_reuse_store_result_allocate(reuse_domain *domain,
                                                 litryn_authored_result **out_result,
                                                 litryn_authored_reuse_result **out_reuse)
{
    litryn_authored_result *result = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    litryn_result status;
    if (!domain_retain(domain))
    {
        return LITRYN_ERROR_LIMIT;
    }
    status = litryn_allocate(domain->allocator, sizeof(*result), alignof(litryn_authored_result),
                             (void **)&result);
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(domain->allocator, sizeof(*reuse),
                                 alignof(litryn_authored_reuse_result), (void **)&reuse);
    }
    if (status != LITRYN_OK)
    {
        litryn_deallocate(domain->allocator, result, sizeof(*result),
                          alignof(litryn_authored_result));
        litryn_reuse_store_domain_release(domain);
        return status;
    }
    *result = (litryn_authored_result){0};
    *reuse = (litryn_authored_reuse_result){0};
    result->allocator = domain->allocator;
    result->contract_version = LITRYN_AUTHORED_CONTRACT_VERSION;
    result->backend = LITRYN_AUTHORED_BACKEND_REUSE_PROOF;
    result->reuse = reuse;
    reuse->domain = domain;
    *out_result = result;
    *out_reuse = reuse;
    return LITRYN_OK;
}

void litryn_authored_reuse_destroy(litryn_authored_reuse_result *reuse)
{
    reuse_domain *domain;
    litryn_allocator allocator;
    if (reuse == NULL)
    {
        return;
    }
    domain = reuse->domain;
    allocator = domain->allocator;
    litryn_reuse_sequence_release(reuse->root_children);
    litryn_reuse_store_pv_destroy(&reuse->locators);
    litryn_reuse_store_pv_destroy(&reuse->parents);
    litryn_reuse_store_pv_destroy(&reuse->catalog);
    litryn_reuse_store_pv_destroy(&reuse->forward_names);
    litryn_reuse_store_pv_destroy(&reuse->forward_nodes);
    litryn_deallocate(allocator, reuse, sizeof(*reuse), alignof(litryn_authored_reuse_result));
    litryn_reuse_store_domain_release(domain);
}

static litryn_result view_clone(const reuse_view *old, reuse_view **out)
{
    reuse_view *view = NULL;
    litryn_result status;
    if (old == NULL || out == NULL || !page_retain(old->page))
    {
        return LITRYN_ERROR_LIMIT;
    }
    status = reuse_allocate(old->domain, sizeof(*view), (void **)&view);
    if (status != LITRYN_OK)
    {
        litryn_reuse_store_page_release(old->page);
        return status;
    }
    memcpy(view, old, sizeof(*view));
    view->reference_count = 1;
    *out = view;
    return LITRYN_OK;
}

static bool view_empty(const reuse_view *view)
{
    return view->occupied_nodes[0] == 0 && view->occupied_nodes[1] == 0 &&
           view->occupied_names[0] == 0 && view->occupied_names[1] == 0;
}

litryn_result litryn_reuse_store_replace_pv(reuse_pv *target, reuse_pv replacement)
{
    if (target == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_reuse_store_pv_destroy(target);
    *target = replacement;
    return LITRYN_OK;
}

litryn_result litryn_reuse_store_catalog_add_page(litryn_authored_reuse_result *reuse,
                                                  reuse_page *page,
                                                  litryn_authored_reuse_measurement *measurement)
{
    reuse_view *view = NULL;
    reuse_pv changed;
    size_t paths = 0;
    size_t count;
    litryn_result status;
    if (reuse == NULL || page == NULL || catalog_get(reuse, page->id) != NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = view_create(page, &view);
    if (status != LITRYN_OK)
    {
        return status;
    }
    count =
        reuse->catalog.count > (size_t)page->id + 1 ? reuse->catalog.count : (size_t)page->id + 1;
    status = pv_set(reuse->domain, &reuse->catalog, page->id, (litryn_u64)(uintptr_t)view, count,
                    &changed, &paths);
    if (status == LITRYN_OK)
    {
        litryn_reuse_store_replace_pv(&reuse->catalog, changed);
        ++reuse->live_pages;
        reuse->catalog_node_capacity += page->node_count;
        reuse->catalog_name_capacity += page->name_count;
        if (measurement != NULL)
        {
            ++measurement->catalog_entries_added;
            metric_add(&measurement->mapping_path_nodes_created, paths);
        }
    }
    view_release(view);
    return status;
}

static litryn_result catalog_set_reverse(litryn_authored_reuse_result *reuse, reuse_ref ref,
                                         bool name, litryn_u32 public_index, bool occupied,
                                         litryn_authored_reuse_measurement *measurement)
{
    reuse_view *old = catalog_get(reuse, ref_page(ref));
    reuse_view *changed_view = NULL;
    reuse_pv changed_catalog;
    size_t paths = 0;
    litryn_u32 slot = ref_slot(ref);
    size_t page_node_count;
    size_t page_name_count;
    litryn_result status;
    if (old == NULL || (name ? slot >= old->page->name_count : slot >= old->page->node_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    page_node_count = old->page->node_count;
    page_name_count = old->page->name_count;
    status = view_clone(old, &changed_view);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (name)
    {
        bitmap_set(changed_view->occupied_names, slot, occupied);
        changed_view->reverse_names[slot] = occupied ? public_index : LITRYN_AUTHORED_INDEX_NONE;
    }
    else
    {
        bitmap_set(changed_view->occupied_nodes, slot, occupied);
        changed_view->reverse_nodes[slot] = occupied ? public_index : LITRYN_AUTHORED_INDEX_NONE;
    }
    status = pv_set(reuse->domain, &reuse->catalog, ref_page(ref),
                    view_empty(changed_view) ? 0 : (litryn_u64)(uintptr_t)changed_view,
                    reuse->catalog.count, &changed_catalog, &paths);
    if (status == LITRYN_OK)
    {
        const bool removed_page = view_empty(changed_view);
        litryn_reuse_store_replace_pv(&reuse->catalog, changed_catalog);
        if (removed_page)
        {
            if (reuse->live_pages == 0 || reuse->catalog_node_capacity < page_node_count ||
                reuse->catalog_name_capacity < page_name_count)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                --reuse->live_pages;
                reuse->catalog_node_capacity -= page_node_count;
                reuse->catalog_name_capacity -= page_name_count;
            }
        }
        if (status == LITRYN_OK && measurement != NULL)
        {
            ++measurement->mapping_entries_changed;
            metric_add(&measurement->mapping_path_nodes_created, paths);
            if (removed_page)
            {
                ++measurement->catalog_entries_removed;
            }
        }
    }
    view_release(changed_view);
    return status;
}

static litryn_result forward_set(litryn_authored_reuse_result *reuse, bool name,
                                 litryn_u32 public_index, reuse_ref ref, size_t new_count,
                                 litryn_authored_reuse_measurement *measurement)
{
    reuse_pv *target = name ? &reuse->forward_names : &reuse->forward_nodes;
    reuse_pv changed;
    size_t paths = 0;
    litryn_result status =
        pv_set(reuse->domain, target, public_index, ref, new_count, &changed, &paths);
    if (status == LITRYN_OK)
    {
        litryn_reuse_store_replace_pv(target, changed);
        if (measurement != NULL)
        {
            ++measurement->mapping_entries_changed;
            metric_add(&measurement->mapping_path_nodes_created, paths);
        }
    }
    return status;
}

static int compare_u32(const void *left, const void *right)
{
    const litryn_u32 a = *(const litryn_u32 *)left;
    const litryn_u32 b = *(const litryn_u32 *)right;
    return a < b ? -1 : a > b ? 1 : 0;
}

litryn_result litryn_reuse_store_remap_names(litryn_authored_reuse_result *reuse,
                                             const reuse_ref *removed, size_t removed_count,
                                             const reuse_ref *added, size_t added_count,
                                             litryn_authored_reuse_measurement *measurement)
{
    const size_t old_count = reuse->name_count;
    size_t new_count;
    litryn_u32 *removed_handles = NULL;
    size_t bytes;
    size_t added_index = 0;
    size_t low_hole_count = 0;
    size_t hole_cursor = 0;
    size_t removed_tail_cursor = 0;
    litryn_result status = LITRYN_OK;
    if (removed_count > old_count || old_count - removed_count > SIZE_MAX - added_count)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    new_count = old_count - removed_count + added_count;
    if (new_count >= LITRYN_AUTHORED_INDEX_NONE ||
        !multiply_size(removed_count, sizeof(*removed_handles), &bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (removed_count != 0)
    {
        status = litryn_allocate(reuse->domain->allocator, bytes, alignof(litryn_u32),
                                 (void **)&removed_handles);
    }
    for (size_t i = 0; status == LITRYN_OK && i < removed_count; ++i)
    {
        reuse_view *view = catalog_get(reuse, ref_page(removed[i]));
        const litryn_u32 slot = ref_slot(removed[i]);
        litryn_u32 handle;
        if (view == NULL || slot >= view->page->name_count)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        handle = view->reverse_names[slot];
        if (handle == LITRYN_AUTHORED_INDEX_NONE)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        removed_handles[i] = handle;
    }
    if (status == LITRYN_OK && removed_count != 0)
    {
        qsort(removed_handles, removed_count, sizeof(*removed_handles), compare_u32);
        for (size_t i = 1; i < removed_count; ++i)
        {
            if (removed_handles[i - 1] == removed_handles[i])
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
        }
        while (status == LITRYN_OK && low_hole_count < removed_count)
        {
            if (measurement != NULL)
            {
                ++measurement->dense_holes_inspected;
            }
            if (removed_handles[low_hole_count] >= new_count)
            {
                break;
            }
            ++low_hole_count;
        }
        removed_tail_cursor = low_hole_count;
    }
    for (size_t i = 0; status == LITRYN_OK && i < removed_count; ++i)
    {
        status = catalog_set_reverse(reuse, removed[i], true, LITRYN_AUTHORED_INDEX_NONE, false,
                                     measurement);
    }
    while (status == LITRYN_OK && hole_cursor < low_hole_count && added_index < added_count)
    {
        const litryn_u32 handle = removed_handles[hole_cursor++];
        status = forward_set(reuse, true, handle, added[added_index],
                             new_count > old_count ? new_count : old_count, measurement);
        if (status == LITRYN_OK)
        {
            status =
                catalog_set_reverse(reuse, added[added_index], true, handle, true, measurement);
        }
        ++added_index;
    }
    for (size_t candidate = new_count; status == LITRYN_OK && candidate < old_count; ++candidate)
    {
        reuse_ref ref;
        litryn_u32 hole;
        if (measurement != NULL)
        {
            ++measurement->dense_tail_candidates_inspected;
        }
        while (removed_tail_cursor < removed_count &&
               removed_handles[removed_tail_cursor] < candidate)
        {
            ++removed_tail_cursor;
        }
        if (removed_tail_cursor < removed_count &&
            removed_handles[removed_tail_cursor] == candidate)
        {
            ++removed_tail_cursor;
            continue;
        }
        if (hole_cursor >= low_hole_count)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        hole = removed_handles[hole_cursor++];
        ref = pv_get(&reuse->forward_names, candidate);
        if (ref == 0)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        status = forward_set(reuse, true, hole, ref, new_count > old_count ? new_count : old_count,
                             measurement);
        if (status == LITRYN_OK)
        {
            status = catalog_set_reverse(reuse, ref, true, hole, true, measurement);
        }
    }
    {
        size_t handle = old_count;
        while (status == LITRYN_OK && added_index < added_count)
        {
            if (handle >= new_count)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            status = forward_set(reuse, true, (litryn_u32)handle, added[added_index], new_count,
                                 measurement);
            if (status == LITRYN_OK)
            {
                status = catalog_set_reverse(reuse, added[added_index], true, (litryn_u32)handle,
                                             true, measurement);
            }
            ++added_index;
            ++handle;
        }
    }
    if (status == LITRYN_OK && hole_cursor != low_hole_count)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        reuse->name_count = new_count;
        reuse->forward_names.count = new_count;
    }
    litryn_deallocate(reuse->domain->allocator, removed_handles, bytes, alignof(litryn_u32));
    return status;
}

typedef struct removed_handle
{
    litryn_u32 handle;
    bool given; /* To a made node standing for the removed one. */
} removed_handle;

static int compare_removed(const void *left, const void *right)
{
    const litryn_u32 a = ((const removed_handle *)left)->handle;
    const litryn_u32 b = ((const removed_handle *)right)->handle;
    return a < b ? -1 : a > b ? 1 : 0;
}

/* The handle a node ref has, LITRYN_AUTHORED_INDEX_NONE for one given none; false for no node. */
static bool node_handle(const litryn_authored_reuse_result *reuse, reuse_ref ref, litryn_u32 *out)
{
    const reuse_view *view = catalog_get(reuse, ref_page(ref));
    if (view == NULL || ref_slot(ref) >= view->page->node_count)
    {
        return false;
    }
    *out = view->reverse_nodes[ref_slot(ref)];
    return true;
}

/* Node `ref` given `handle` in both directions; the forward map then counts `count` handles. */
static litryn_result node_give(litryn_authored_reuse_result *reuse, litryn_u32 handle,
                               reuse_ref ref, size_t count,
                               litryn_authored_reuse_measurement *measurement)
{
    litryn_result status = forward_set(reuse, false, handle, ref, count, measurement);
    return status == LITRYN_OK ? catalog_set_reverse(reuse, ref, false, handle, true, measurement)
                               : status;
}

/* Every live node renumbered in handle order to [0, live count), leaving no hole. */
static litryn_result compact(litryn_authored_reuse_result *reuse,
                             litryn_authored_reuse_measurement *measurement)
{
    size_t next = 0;
    litryn_result status = LITRYN_OK;
    for (size_t h = 0; status == LITRYN_OK && h < reuse->node_count; ++h)
    {
        const reuse_ref ref = pv_get(&reuse->forward_nodes, h);
        if (ref != 0 && h != next)
        {
            status = node_give(reuse, (litryn_u32)next, ref, reuse->node_count, measurement);
        }
        next += ref != 0;
    }
    if (status == LITRYN_OK)
    {
        reuse->node_count = next;
        reuse->forward_nodes.count = next;
        reuse->node_holes = 0;
        if (measurement != NULL)
        {
            measurement->renumbered = true;
        }
    }
    return status;
}

litryn_result litryn_reuse_store_remap_nodes(litryn_authored_reuse_result *reuse,
                                             const reuse_ref *removed, size_t removed_count,
                                             const reuse_ref *added, size_t added_count,
                                             const reuse_handle_pair *pairs, size_t pair_count,
                                             litryn_authored_reuse_measurement *measurement)
{
    removed_handle *handles = NULL; /* The removed handles ascending. */
    size_t bytes = 0;
    size_t count = reuse->node_count;
    size_t holes = 0;
    litryn_result status = LITRYN_OK;
    if (removed_count > count || !multiply_size(removed_count, sizeof(*handles), &bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (removed_count != 0)
    {
        status = litryn_allocate(reuse->domain->allocator, bytes, alignof(removed_handle),
                                 (void **)&handles);
    }
    for (size_t i = 0; status == LITRYN_OK && i < removed_count; ++i)
    {
        handles[i].given = false;
        status = node_handle(reuse, removed[i], &handles[i].handle) &&
                         handles[i].handle != LITRYN_AUTHORED_INDEX_NONE
                     ? LITRYN_OK
                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK && removed_count != 0)
    {
        qsort(handles, removed_count, sizeof(*handles), compare_removed);
        for (size_t i = 1; status == LITRYN_OK && i < removed_count; ++i)
        {
            status = handles[i - 1].handle == handles[i].handle ? LITRYN_ERROR_INVALID_ARGUMENT
                                                                : LITRYN_OK;
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < removed_count; ++i)
    {
        status = catalog_set_reverse(reuse, removed[i], false, LITRYN_AUTHORED_INDEX_NONE, false,
                                     measurement);
    }
    /* Each pair takes a removed handle not yet given, for a made node given none. */
    for (size_t i = 0; status == LITRYN_OK && i < pair_count; ++i)
    {
        const removed_handle key = {.handle = pairs[i].handle};
        removed_handle *at = removed_count == 0 ? NULL
                                                : bsearch(&key, handles, removed_count,
                                                          sizeof(*handles), compare_removed);
        litryn_u32 had;
        status = at && !at->given && node_handle(reuse, pairs[i].made, &had) &&
                         had == LITRYN_AUTHORED_INDEX_NONE
                     ? node_give(reuse, pairs[i].handle, pairs[i].made, count, measurement)
                     : LITRYN_ERROR_INVALID_ARGUMENT;
        if (status == LITRYN_OK)
        {
            at->given = true;
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < removed_count; ++i)
    {
        if (!handles[i].given)
        {
            status = forward_set(reuse, false, handles[i].handle, 0, count, measurement);
            ++holes;
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < added_count; ++i)
    {
        litryn_u32 had;
        if (!node_handle(reuse, added[i], &had))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (had == LITRYN_AUTHORED_INDEX_NONE)
        {
            status = count + 1 >= LITRYN_AUTHORED_INDEX_NONE
                         ? LITRYN_ERROR_OVERFLOW
                         : node_give(reuse, (litryn_u32)count, added[i], count + 1, measurement);
            count += status == LITRYN_OK;
        }
    }
    litryn_deallocate(reuse->domain->allocator, handles, bytes, alignof(removed_handle));
    if (status == LITRYN_OK)
    {
        reuse->node_count = count;
        reuse->node_holes += holes;
        if (reuse->node_holes >= LITRYN_REUSE_COMPACT_FLOOR && reuse->node_holes > count / 2)
        {
            status = compact(reuse, measurement);
        }
    }
    return status;
}

litryn_result litryn_reuse_store_locator_set(litryn_authored_reuse_result *reuse, litryn_u32 group,
                                             litryn_u64 key, litryn_u64 parent,
                                             litryn_authored_reuse_measurement *measurement)
{
    reuse_pv changed;
    size_t paths = 0;
    size_t count =
        reuse->locators.count > (size_t)group + 1 ? reuse->locators.count : (size_t)group + 1;
    litryn_result status =
        pv_set(reuse->domain, &reuse->locators, group, key, count, &changed, &paths);
    if (status == LITRYN_OK)
    {
        litryn_reuse_store_replace_pv(&reuse->locators, changed);
        if (measurement != NULL)
        {
            ++measurement->origin_locators_changed;
            metric_add(&measurement->origin_placement_paths_created, paths);
        }
    }
    /* A parent is written where it is set, or where one was: zero is the default. */
    if (status == LITRYN_OK && (parent || pv_get(&reuse->parents, group)))
    {
        paths = 0;
        status = pv_set(reuse->domain, &reuse->parents, group, parent, count, &changed, &paths);
        if (status == LITRYN_OK)
        {
            litryn_reuse_store_replace_pv(&reuse->parents, changed);
            if (measurement != NULL)
            {
                metric_add(&measurement->origin_placement_paths_created, paths);
            }
        }
    }
    return status;
}

litryn_result litryn_reuse_store_item_locators(litryn_authored_reuse_result *reuse,
                                               const reuse_rope_item *item, bool set,
                                               litryn_authored_reuse_measurement *measurement)
{
    litryn_result status = LITRYN_OK;
    for (litryn_u32 g = 0; status == LITRYN_OK && g < item->group_count; ++g)
    {
        status = litryn_reuse_store_locator_set(reuse, item->group + g, set ? item->order_key : 0,
                                                0, measurement);
    }
    reuse_rope_cursor cursor;
    reuse_rope_item nested;
    if (status == LITRYN_OK && item->body)
    {
        status = litryn_reuse_sequence_cursor_init(item->body, &cursor);
        while (status == LITRYN_OK &&
               litryn_reuse_sequence_cursor_next(&cursor, &nested) == LITRYN_OK)
        {
            for (litryn_u32 g = 0; status == LITRYN_OK && g < nested.group_count; ++g)
            {
                status = litryn_reuse_store_locator_set(reuse, nested.group + g,
                                                        set ? nested.order_key : 0,
                                                        set ? item->order_key : 0, measurement);
            }
        }
    }
    return status;
}

static litryn_result placement_rebase(litryn_authored_reuse_result *reuse,
                                      litryn_authored_reuse_measurement *measurement)
{
    reuse_rope_item *items = NULL;
    reuse_rope *rebuilt = NULL;
    reuse_pv locator_tree;
    reuse_pv parent_tree;
    size_t item_bytes;
    size_t cursor = 0;
    litryn_result status;
    if (reuse->root_children == NULL)
    {
        return LITRYN_OK;
    }
    if (!multiply_size(reuse->root_children->item_count, sizeof(*items), &item_bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status = litryn_allocate(reuse->domain->allocator, item_bytes, alignof(reuse_rope_item),
                             (void **)&items);
    if (status != LITRYN_OK)
    {
        litryn_deallocate(reuse->domain->allocator, items, item_bytes, alignof(reuse_rope_item));
        return status;
    }
    locator_tree = (reuse_pv){
        .root = NULL,
        .count = reuse->locators.count,
        .depth = reuse->locators.depth,
        .kind = REUSE_PV_VALUES,
    };
    parent_tree = locator_tree;
    status = litryn_reuse_sequence_to_array(reuse->root_children, items, &cursor);
    for (size_t i = 0; status == LITRYN_OK && i < cursor; ++i)
    {
        if (i + 1 > UINT64_MAX / reuse->domain->order_stride)
        {
            status = LITRYN_ERROR_LIMIT;
            break;
        }
        items[i].order_key = (litryn_u64)(i + 1) * reuse->domain->order_stride;
        if (items[i].group_count == 0 || items[i].group > UINT32_MAX - (items[i].group_count - 1) ||
            (size_t)items[i].group + items[i].group_count > reuse->locators.count)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        for (litryn_u32 group_offset = 0;
             status == LITRYN_OK && group_offset < items[i].group_count; ++group_offset)
        {
            reuse_pv changed;
            size_t paths = 0;
            status = pv_set(reuse->domain, &locator_tree, items[i].group + group_offset,
                            items[i].order_key, reuse->locators.count, &changed, &paths);
            if (status == LITRYN_OK)
            {
                litryn_reuse_store_replace_pv(&locator_tree, changed);
                if (measurement != NULL)
                {
                    metric_add(&measurement->origin_placement_paths_created, paths);
                }
            }
        }
        /* A body's groups keep their keys in it, under the root item's new one. */
        reuse_rope_cursor body_cursor;
        reuse_rope_item nested;
        if (status == LITRYN_OK && items[i].body)
        {
            status = litryn_reuse_sequence_cursor_init(items[i].body, &body_cursor);
            while (status == LITRYN_OK &&
                   litryn_reuse_sequence_cursor_next(&body_cursor, &nested) == LITRYN_OK)
            {
                for (litryn_u32 g = 0; status == LITRYN_OK && g < nested.group_count; ++g)
                {
                    reuse_pv changed;
                    size_t paths = 0;
                    if ((size_t)nested.group + g >= reuse->locators.count)
                    {
                        status = LITRYN_ERROR_INVALID_ARGUMENT;
                        break;
                    }
                    status = pv_set(reuse->domain, &locator_tree, nested.group + g,
                                    nested.order_key, reuse->locators.count, &changed, &paths);
                    if (status == LITRYN_OK)
                    {
                        litryn_reuse_store_replace_pv(&locator_tree, changed);
                        status =
                            pv_set(reuse->domain, &parent_tree, nested.group + g,
                                   items[i].order_key, reuse->locators.count, &changed, &paths);
                    }
                    if (status == LITRYN_OK)
                    {
                        litryn_reuse_store_replace_pv(&parent_tree, changed);
                    }
                }
            }
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_sequence_build(reuse->domain, items, cursor, &rebuilt, measurement);
    }
    if (status == LITRYN_OK)
    {
        litryn_reuse_sequence_release(reuse->root_children);
        reuse->root_children = rebuilt;
        rebuilt = NULL;
        litryn_reuse_store_replace_pv(&reuse->locators, locator_tree);
        locator_tree = (reuse_pv){0};
        litryn_reuse_store_replace_pv(&reuse->parents, parent_tree);
        parent_tree = (reuse_pv){0};
        if (measurement != NULL)
        {
            ++measurement->placement_rebases;
            metric_add(&measurement->placement_rebase_items, cursor);
            for (size_t i = 0; i < cursor; ++i)
            {
                metric_add(&measurement->origin_locators_changed, items[i].group_count);
            }
        }
    }
    litryn_reuse_store_pv_destroy(&locator_tree);
    litryn_reuse_store_pv_destroy(&parent_tree);
    litryn_reuse_sequence_release(rebuilt);
    litryn_deallocate(reuse->domain->allocator, items, item_bytes, alignof(reuse_rope_item));
    return status;
}

static litryn_result assign_order_keys_once(const reuse_rope *rope, size_t insertion_index,
                                            size_t removal_count, reuse_rope_item *items,
                                            size_t count)
{
    reuse_rope_item previous;
    reuse_rope_item next;
    const size_t old_count = rope == NULL ? 0 : rope->item_count;
    size_t next_index;
    litryn_u64 low = 0;
    litryn_u64 high = UINT64_MAX;
    litryn_u64 step;
    litryn_u64 divisor;
    if (insertion_index > old_count || removal_count > old_count - insertion_index)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count == removal_count && count != 0)
    {
        for (size_t i = 0; i < count; ++i)
        {
            if (litryn_reuse_sequence_get(rope, insertion_index + i, &previous, NULL) != LITRYN_OK)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            items[i].order_key = previous.order_key;
        }
        return LITRYN_OK;
    }
    if (count == 0)
    {
        return LITRYN_OK;
    }
    if (insertion_index != 0 &&
        litryn_reuse_sequence_get(rope, insertion_index - 1, &previous, NULL) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (insertion_index != 0)
    {
        low = previous.order_key;
    }
    next_index = insertion_index + removal_count;
    if (next_index < old_count)
    {
        if (litryn_reuse_sequence_get(rope, next_index, &next, NULL) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        high = next.order_key;
    }
    if (low >= high)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    divisor = (litryn_u64)count;
    if ((size_t)divisor != count || divisor == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++divisor;
    step = (high - low) / divisor;
    if (step == 0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; i < count; ++i)
    {
        items[i].order_key = low + step * (litryn_u64)(i + 1);
    }
    return LITRYN_OK;
}

litryn_result litryn_reuse_store_assign_body_keys(const reuse_rope *body, size_t insertion_index,
                                                  size_t removal_count, reuse_rope_item *items,
                                                  size_t count)
{
    return assign_order_keys_once(body, insertion_index, removal_count, items, count);
}

litryn_result litryn_reuse_store_assign_order_keys(litryn_authored_reuse_result *reuse,
                                                   size_t insertion_index, size_t removal_count,
                                                   reuse_rope_item *items, size_t count,
                                                   litryn_authored_reuse_measurement *measurement)
{
    litryn_result status =
        assign_order_keys_once(reuse->root_children, insertion_index, removal_count, items, count);
    if (status != LITRYN_ERROR_LIMIT)
    {
        return status;
    }
    status = placement_rebase(reuse, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return assign_order_keys_once(reuse->root_children, insertion_index, removal_count, items,
                                  count);
}

litryn_result litryn_reuse_store_clone(const litryn_authored_result *old_result,
                                       litryn_authored_result **out_result,
                                       litryn_authored_reuse_result **out_reuse)
{
    const litryn_authored_reuse_result *old = old_result->reuse;
    litryn_authored_result *result = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    litryn_result status = litryn_reuse_store_result_allocate(old->domain, &result, &reuse);
    if (status != LITRYN_OK)
    {
        return status;
    }
    reuse->source = old->source;
    reuse->node_count = old->node_count;
    reuse->node_holes = old->node_holes;
    reuse->name_count = old->name_count;
    reuse->root = old->root;
    reuse->content = old->content;

    reuse->root_ref = old->root_ref;
    reuse->content_ref = old->content_ref;
    reuse->configuration_ref = old->configuration_ref;
    reuse->tail_gap = old->tail_gap;
    reuse->live_pages = old->live_pages;
    reuse->catalog_node_capacity = old->catalog_node_capacity;
    reuse->catalog_name_capacity = old->catalog_name_capacity;
    status = pv_share(&old->forward_nodes, &reuse->forward_nodes);
    if (status == LITRYN_OK)
    {
        status = pv_share(&old->forward_names, &reuse->forward_names);
    }
    if (status == LITRYN_OK)
    {
        status = pv_share(&old->catalog, &reuse->catalog);
    }
    if (status == LITRYN_OK)
    {
        status = pv_share(&old->locators, &reuse->locators);
    }
    if (status == LITRYN_OK)
    {
        status = pv_share(&old->parents, &reuse->parents);
    }
    if (status == LITRYN_OK && old->root_children != NULL &&
        !litryn_reuse_sequence_retain(old->root_children))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK)
    {
        reuse->root_children = old->root_children;
        *out_result = result;
        *out_reuse = reuse;
        return LITRYN_OK;
    }
    litryn_authored_result_destroy(result);
    return status;
}
