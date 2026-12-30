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
    domain->next_body_id = 1;
    domain->next_import = 1;
    domain->next_numbering = 1;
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

litryn_result litryn_reuse_store_body_create(reuse_domain *domain, reuse_rope *items,
                                             reuse_ref content, litryn_u32 group, size_t start,
                                             reuse_body **out)
{
    reuse_body *body = NULL;
    if (items != NULL && !litryn_reuse_sequence_retain(items))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_result status = reuse_allocate(domain, sizeof(*body), (void **)&body);
    if (status != LITRYN_OK)
    {
        litryn_reuse_sequence_release(items);
        return status;
    }
    *body = (reuse_body){.domain = domain,
                         .reference_count = 1,
                         .items = items,
                         .content = content,
                         .group = group,
                         .start = start};
    *out = body;
    return LITRYN_OK;
}

static bool body_retain(reuse_body *body)
{
    if (body->reference_count == SIZE_MAX || !retain_permitted(body->domain))
    {
        return false;
    }
    ++body->reference_count;
    ++body->domain->retain_calls;
    return true;
}

void litryn_reuse_store_body_release(reuse_body *body)
{
    if (body == NULL)
    {
        return;
    }
    reuse_domain *domain = body->domain;
    ++domain->ownership_release_calls;
    if (--body->reference_count == 0)
    {
        litryn_reuse_sequence_release(body->items);
        reuse_deallocate(domain, body, sizeof(*body));
    }
}

litryn_result litryn_reuse_store_book_create(reuse_domain *domain, size_t files, size_t runs,
                                             reuse_book **out)
{
    reuse_book *book = NULL;
    size_t bytes;
    size_t run_bytes;
    _Static_assert(alignof(reuse_book) >= alignof(reuse_run) &&
                       alignof(reuse_book_file) >= alignof(reuse_run),
                   "the runs stand behind the files");
    if (!multiply_size(files, sizeof(book->files[0]), &bytes) ||
        !add_size(bytes, sizeof(*book), &bytes) ||
        !multiply_size(runs, sizeof(reuse_run), &run_bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t first_run = bytes;
    if (!add_size(bytes, run_bytes, &bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_result status = reuse_allocate(domain, bytes, (void **)&book);
    if (status != LITRYN_OK)
    {
        return status;
    }
    memset(book, 0, bytes);
    book->domain = domain;
    book->reference_count = 1;
    book->bytes = bytes;
    book->file_count = files;
    book->runs = (reuse_run *)(void *)((unsigned char *)book + first_run);
    *out = book;
    return LITRYN_OK;
}

void litryn_reuse_store_book_release(reuse_book *book)
{
    if (book != NULL && --book->reference_count == 0)
    {
        reuse_deallocate(book->domain, book, book->bytes);
    }
}

static bool pv_value_retain(reuse_pv_kind kind, litryn_u64 value)
{
    if (kind == REUSE_PV_VALUES || value == 0)
    {
        return true;
    }
    return kind == REUSE_PV_CATALOG ? view_retain((reuse_view *)(uintptr_t)value)
                                    : body_retain((reuse_body *)(uintptr_t)value);
}

/* Small map-loop primitives remain local and inline: an extra dispatch at
 * every catalog slot changes bulk-removal cost after translation-unit splits. */
static inline void pv_value_release(reuse_pv_kind kind, litryn_u64 value)
{
    if (kind == REUSE_PV_CATALOG)
    {
        view_release((reuse_view *)(uintptr_t)value);
    }
    else if (kind == REUSE_PV_BODIES)
    {
        litryn_reuse_store_body_release((reuse_body *)(uintptr_t)value);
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

/* A copy of a node other maps hold too, holding what it holds. */
static litryn_result pv_node_copy(reuse_domain *domain, const reuse_pv_node *old,
                                  reuse_pv_kind kind, reuse_pv_node **out)
{
    reuse_pv_node *node = NULL;
    const litryn_result status = pv_node_create(domain, old->leaf, &node);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < REUSE_PV_FANOUT; ++i)
    {
        if (old->leaf ? !pv_value_retain(kind, old->as.values[i])
                      : old->as.children[i] != NULL && !pv_node_retain(old->as.children[i]))
        {
            pv_node_release(node, kind);
            return LITRYN_ERROR_LIMIT;
        }
        if (old->leaf)
        {
            node->as.values[i] = old->as.values[i];
        }
        else
        {
            node->as.children[i] = old->as.children[i];
        }
    }
    *out = node;
    return LITRYN_OK;
}

/* The map deep enough for `count` values, and counting them: one it counts but has no node for
 * reads as none, never as another. A failure leaves the map naming what it did. */
static litryn_result pv_grow(reuse_domain *domain, reuse_pv *vector, size_t count, size_t *paths)
{
    for (; count > pv_capacity(vector->depth); ++vector->depth)
    {
        if (vector->root != NULL)
        {
            reuse_pv_node *root = NULL;
            const litryn_result status = pv_node_create(domain, false, &root);
            if (status != LITRYN_OK)
            {
                return status;
            }
            root->as.children[0] = vector->root;
            vector->root = root;
            ++*paths;
        }
    }
    vector->count = vector->count > count ? vector->count : count;
    return LITRYN_OK;
}

/* The value at `index` of a map, every node above it the map's alone: one it shares with another
 * result is copied, one it has alone already (made by this edit) is changed where it stands, so a
 * run of changes copies each node once. The map grows to `count` values. A failure leaves the map
 * naming what it did. */
static litryn_result pv_own(reuse_domain *domain, reuse_pv *vector, size_t index, size_t count,
                            litryn_u64 **out, size_t *paths)
{
    if (count == 0 || index >= count || count > LITRYN_AUTHORED_INDEX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result grown = pv_grow(domain, vector, count, paths);
    if (grown != LITRYN_OK)
    {
        return grown;
    }
    reuse_pv_node **at = &vector->root;
    for (unsigned level = vector->depth;; --level)
    {
        if (*at == NULL || (*at)->reference_count != 1)
        {
            reuse_pv_node *node = NULL;
            const litryn_result status = *at == NULL
                                             ? pv_node_create(domain, level == 0, &node)
                                             : pv_node_copy(domain, *at, vector->kind, &node);
            if (status != LITRYN_OK)
            {
                return status;
            }
            pv_node_release(*at, vector->kind);
            *at = node;
            ++*paths;
        }
        if (level == 0)
        {
            *out = &(*at)->as.values[index & (REUSE_PV_FANOUT - 1u)];
            return LITRYN_OK;
        }
        at = &(*at)->as.children[(index >> (REUSE_PV_SHIFT * level)) & (REUSE_PV_FANOUT - 1u)];
    }
}

static bool pv_node_empty(const reuse_pv_node *node)
{
    bool empty = true;
    for (size_t i = 0; empty && i < REUSE_PV_FANOUT; ++i)
    {
        empty = node->leaf ? node->as.values[i] == 0 : node->as.children[i] == NULL;
    }
    return empty;
}

/* The nodes above `index` that hold nothing any more dropped, each the map's alone. */
static void pv_prune(reuse_pv *vector, size_t index)
{
    for (unsigned height = 0; height <= vector->depth; ++height)
    {
        reuse_pv_node **at = &vector->root;
        for (unsigned level = vector->depth; level != height; --level)
        {
            at = &(*at)->as.children[(index >> (REUSE_PV_SHIFT * level)) & (REUSE_PV_FANOUT - 1u)];
        }
        if (!pv_node_empty(*at))
        {
            return;
        }
        pv_node_release(*at, vector->kind);
        *at = NULL;
    }
}

/* Value `index` of a map set, the map holding it; zero clears it. */
static litryn_result pv_put(reuse_domain *domain, reuse_pv *vector, size_t index, litryn_u64 value,
                            size_t count, size_t *paths)
{
    if (value == 0 && pv_get(vector, index) == 0)
    {
        return pv_grow(domain, vector, count, paths);
    }
    litryn_u64 *slot = NULL;
    const litryn_result status = pv_own(domain, vector, index, count, &slot, paths);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!pv_value_retain(vector->kind, value))
    {
        return LITRYN_ERROR_LIMIT;
    }
    pv_value_release(vector->kind, *slot);
    *slot = value;
    if (value == 0)
    {
        pv_prune(vector, index);
    }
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
    litryn_reuse_store_book_release(reuse->book);
    litryn_reuse_store_pv_destroy(&reuse->locators);
    litryn_reuse_store_pv_destroy(&reuse->parents);
    litryn_reuse_store_pv_destroy(&reuse->bodies);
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

litryn_result litryn_reuse_store_catalog_add_page(litryn_authored_reuse_result *reuse,
                                                  reuse_page *page,
                                                  litryn_authored_reuse_measurement *measurement)
{
    reuse_view *view = NULL;
    size_t paths = 0;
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
    status = pv_put(reuse->domain, &reuse->catalog, page->id, (litryn_u64)(uintptr_t)view,
                    (size_t)page->id + 1, &paths);
    if (status == LITRYN_OK)
    {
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

/* A page's view, this result's alone: one another result holds too is copied. */
static litryn_result catalog_own(litryn_authored_reuse_result *reuse, litryn_u32 page_id,
                                 reuse_view **out, size_t *paths)
{
    litryn_u64 *slot = NULL;
    litryn_result status =
        pv_own(reuse->domain, &reuse->catalog, page_id, reuse->catalog.count, &slot, paths);
    if (status != LITRYN_OK)
    {
        return status;
    }
    reuse_view *view = (reuse_view *)(uintptr_t)*slot;
    if (view->reference_count != 1)
    {
        reuse_view *copy = NULL;
        status = view_clone(view, &copy);
        if (status != LITRYN_OK)
        {
            return status;
        }
        view_release(view);
        *slot = (litryn_u64)(uintptr_t)copy;
        view = copy;
    }
    *out = view;
    return LITRYN_OK;
}

static litryn_result catalog_set_reverse(litryn_authored_reuse_result *reuse, reuse_ref ref,
                                         bool name, litryn_u32 public_index, bool occupied,
                                         litryn_authored_reuse_measurement *measurement)
{
    const reuse_view *old = catalog_get(reuse, ref_page(ref));
    const litryn_u32 slot = ref_slot(ref);
    if (old == NULL || (name ? slot >= old->page->name_count : slot >= old->page->node_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t page_node_count = old->page->node_count;
    const size_t page_name_count = old->page->name_count;
    reuse_view *view = NULL;
    size_t paths = 0;
    litryn_result status = catalog_own(reuse, ref_page(ref), &view, &paths);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (name)
    {
        bitmap_set(view->occupied_names, slot, occupied);
        view->reverse_names[slot] = occupied ? public_index : LITRYN_AUTHORED_INDEX_NONE;
    }
    else
    {
        bitmap_set(view->occupied_nodes, slot, occupied);
        view->reverse_nodes[slot] = occupied ? public_index : LITRYN_AUTHORED_INDEX_NONE;
    }
    const bool removed_page = view_empty(view);
    if (removed_page)
    {
        status =
            pv_put(reuse->domain, &reuse->catalog, ref_page(ref), 0, reuse->catalog.count, &paths);
        if (status == LITRYN_OK &&
            (reuse->live_pages == 0 || reuse->catalog_node_capacity < page_node_count ||
             reuse->catalog_name_capacity < page_name_count))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (status == LITRYN_OK)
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
        measurement->catalog_entries_removed += removed_page;
    }
    return status;
}

static litryn_result forward_set(litryn_authored_reuse_result *reuse, bool name,
                                 litryn_u32 public_index, reuse_ref ref, size_t new_count,
                                 litryn_authored_reuse_measurement *measurement)
{
    size_t paths = 0;
    const litryn_result status =
        pv_put(reuse->domain, name ? &reuse->forward_names : &reuse->forward_nodes, public_index,
               ref, new_count, &paths);
    if (status == LITRYN_OK && measurement != NULL)
    {
        ++measurement->mapping_entries_changed;
        metric_add(&measurement->mapping_path_nodes_created, paths);
    }
    return status;
}

/* The handle a node's or name's ref has, LITRYN_AUTHORED_INDEX_NONE for one given none; false for
 * no such record. */
static bool record_handle(const litryn_authored_reuse_result *reuse, bool name, reuse_ref ref,
                          litryn_u32 *out)
{
    const reuse_view *view = catalog_get(reuse, ref_page(ref));
    const litryn_u32 slot = ref_slot(ref);
    if (view == NULL || slot >= (name ? view->page->name_count : view->page->node_count))
    {
        return false;
    }
    *out = name ? view->reverse_names[slot] : view->reverse_nodes[slot];
    return true;
}

/* Record `ref` given `handle` in both directions; the forward map then counts `count` handles. */
static litryn_result give(litryn_authored_reuse_result *reuse, bool name, litryn_u32 handle,
                          reuse_ref ref, size_t count,
                          litryn_authored_reuse_measurement *measurement)
{
    const litryn_result status = forward_set(reuse, name, handle, ref, count, measurement);
    return status == LITRYN_OK ? catalog_set_reverse(reuse, ref, name, handle, true, measurement)
                               : status;
}

typedef struct removed_handle
{
    litryn_u32 handle;
    bool given; /* To a made record standing for the removed one. */
} removed_handle;

static int compare_removed(const void *left, const void *right)
{
    const litryn_u32 a = ((const removed_handle *)left)->handle;
    const litryn_u32 b = ((const removed_handle *)right)->handle;
    return a < b ? -1 : a > b ? 1 : 0;
}

/* The removed records let go of their handles and each pair's made record takes its own: *out the
 * handles left, ascending, *out_count of them in an array of *out_bytes the caller frees. */
static litryn_result hand_over(litryn_authored_reuse_result *reuse, bool name,
                               const reuse_ref *removed, size_t removed_count,
                               const reuse_handle_pair *pairs, size_t pair_count,
                               removed_handle **out, size_t *out_count, size_t *out_bytes,
                               litryn_authored_reuse_measurement *measurement)
{
    removed_handle *handles = NULL;
    const size_t count = name ? reuse->name_count : reuse->node_count;
    size_t bytes = 0;
    litryn_result status = LITRYN_OK;
    *out = NULL;
    *out_count = 0;
    *out_bytes = 0;
    if (removed_count > count || !multiply_size(removed_count, sizeof(*handles), &bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (removed_count == 0)
    {
        return pair_count == 0 ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_allocate(reuse->domain->allocator, bytes, alignof(removed_handle),
                             (void **)&handles);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out = handles;
    *out_bytes = bytes;
    for (size_t i = 0; status == LITRYN_OK && i < removed_count; ++i)
    {
        handles[i].given = false;
        status = record_handle(reuse, name, removed[i], &handles[i].handle) &&
                         handles[i].handle != LITRYN_AUTHORED_INDEX_NONE
                     ? LITRYN_OK
                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        qsort(handles, removed_count, sizeof(*handles), compare_removed);
    }
    for (size_t i = 1; status == LITRYN_OK && i < removed_count; ++i)
    {
        status =
            handles[i - 1].handle == handles[i].handle ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    for (size_t i = 0; status == LITRYN_OK && i < removed_count; ++i)
    {
        status = catalog_set_reverse(reuse, removed[i], name, LITRYN_AUTHORED_INDEX_NONE, false,
                                     measurement);
    }
    /* Each pair takes a removed handle not yet given, for a made record given none. */
    for (size_t i = 0; status == LITRYN_OK && i < pair_count; ++i)
    {
        const removed_handle key = {.handle = pairs[i].handle};
        removed_handle *at =
            bsearch(&key, handles, removed_count, sizeof(*handles), compare_removed);
        litryn_u32 had;
        status = at && !at->given && record_handle(reuse, name, pairs[i].made, &had) &&
                         had == LITRYN_AUTHORED_INDEX_NONE
                     ? give(reuse, name, pairs[i].handle, pairs[i].made, count, measurement)
                     : LITRYN_ERROR_INVALID_ARGUMENT;
        if (status == LITRYN_OK)
        {
            at->given = true;
        }
    }
    size_t left = 0;
    for (size_t i = 0; status == LITRYN_OK && i < removed_count; ++i)
    {
        if (!handles[i].given)
        {
            handles[left++] = handles[i];
        }
    }
    *out_count = left;
    return status;
}

litryn_result litryn_reuse_store_remap_names(litryn_authored_reuse_result *reuse,
                                             const reuse_ref *removed, size_t removed_count,
                                             const reuse_ref *added, size_t added_count,
                                             const reuse_handle_pair *pairs, size_t pair_count,
                                             litryn_authored_reuse_measurement *measurement)
{
    const size_t old_count = reuse->name_count;
    removed_handle *holes = NULL;
    size_t hole_count = 0;
    size_t bytes = 0;
    litryn_result status = hand_over(reuse, true, removed, removed_count, pairs, pair_count, &holes,
                                     &hole_count, &bytes, measurement);
    size_t made = 0;
    for (size_t i = 0; status == LITRYN_OK && i < added_count; ++i)
    {
        litryn_u32 had;
        status =
            record_handle(reuse, true, added[i], &had) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
        made += status == LITRYN_OK && had == LITRYN_AUTHORED_INDEX_NONE;
    }
    const size_t kept = old_count - hole_count;
    if (status == LITRYN_OK && made >= LITRYN_AUTHORED_INDEX_NONE - kept)
    {
        status = LITRYN_ERROR_OVERFLOW;
    }
    const size_t new_count = kept + made;
    const size_t widest = new_count > old_count ? new_count : old_count;
    /* The added names fill the holes below the new count, then append. */
    size_t hole = 0;
    size_t next = old_count;
    for (size_t i = 0; status == LITRYN_OK && i < added_count; ++i)
    {
        litryn_u32 had = 0;
        if (!record_handle(reuse, true, added[i], &had) || had != LITRYN_AUTHORED_INDEX_NONE)
        {
            continue;
        }
        const bool filled = hole < hole_count && holes[hole].handle < new_count;
        const size_t handle = filled ? holes[hole++].handle : next++;
        if (measurement != NULL)
        {
            measurement->dense_holes_inspected += filled;
        }
        status = handle < new_count
                     ? give(reuse, true, (litryn_u32)handle, added[i], widest, measurement)
                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The names past the new count move into the holes left below it. */
    size_t tail = hole;
    for (size_t candidate = new_count; status == LITRYN_OK && candidate < old_count; ++candidate)
    {
        if (measurement != NULL)
        {
            ++measurement->dense_tail_candidates_inspected;
        }
        while (tail < hole_count && holes[tail].handle < candidate)
        {
            ++tail;
        }
        if (tail < hole_count && holes[tail].handle == candidate)
        {
            continue;
        }
        const reuse_ref ref = pv_get(&reuse->forward_names, candidate);
        status = hole < hole_count && holes[hole].handle < new_count && ref != 0
                     ? give(reuse, true, holes[hole].handle, ref, widest, measurement)
                     : LITRYN_ERROR_INVALID_ARGUMENT;
        ++hole;
    }
    if (status == LITRYN_OK && hole < hole_count && holes[hole].handle < new_count)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        reuse->name_count = new_count;
        reuse->forward_names.count = new_count;
    }
    litryn_deallocate(reuse->domain->allocator, holes, bytes, alignof(removed_handle));
    return status;
}

/* Every live node renumbered in handle order to [0, live count), leaving no hole. */
static litryn_result compact(litryn_authored_reuse_result *reuse,
                             litryn_authored_reuse_measurement *measurement)
{
    size_t next = 0;
    litryn_result status =
        reuse->domain->next_numbering == UINT32_MAX ? LITRYN_ERROR_LIMIT : LITRYN_OK;
    for (size_t h = 0; status == LITRYN_OK && h < reuse->node_count; ++h)
    {
        const reuse_ref ref = pv_get(&reuse->forward_nodes, h);
        if (ref != 0 && h != next)
        {
            status = give(reuse, false, (litryn_u32)next, ref, reuse->node_count, measurement);
        }
        next += ref != 0;
    }
    if (status == LITRYN_OK)
    {
        reuse->node_count = next;
        reuse->forward_nodes.count = next;
        reuse->node_holes = 0;
        reuse->numbering = reuse->domain->next_numbering++;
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
    removed_handle *holes = NULL;
    size_t hole_count = 0;
    size_t bytes = 0;
    size_t count = reuse->node_count;
    litryn_result status = hand_over(reuse, false, removed, removed_count, pairs, pair_count,
                                     &holes, &hole_count, &bytes, measurement);
    for (size_t i = 0; status == LITRYN_OK && i < hole_count; ++i)
    {
        status = forward_set(reuse, false, holes[i].handle, 0, count, measurement);
    }
    for (size_t i = 0; status == LITRYN_OK && i < added_count; ++i)
    {
        litryn_u32 had;
        if (!record_handle(reuse, false, added[i], &had))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (had == LITRYN_AUTHORED_INDEX_NONE)
        {
            status = count + 1 >= LITRYN_AUTHORED_INDEX_NONE
                         ? LITRYN_ERROR_OVERFLOW
                         : give(reuse, false, (litryn_u32)count, added[i], count + 1, measurement);
            count += status == LITRYN_OK;
        }
    }
    litryn_deallocate(reuse->domain->allocator, holes, bytes, alignof(removed_handle));
    if (status == LITRYN_OK)
    {
        reuse->node_count = count;
        reuse->node_holes += hole_count;
        if (reuse->node_holes >= LITRYN_REUSE_COMPACT_FLOOR && reuse->node_holes > count / 2)
        {
            status = compact(reuse, measurement);
        }
    }
    return status;
}

/* Origin group `group` placed at the item of `key` in `body`; key zero for one gone. */
static litryn_result place_group(litryn_authored_reuse_result *reuse, litryn_u32 group,
                                 litryn_u64 key, litryn_u32 body,
                                 litryn_authored_reuse_measurement *measurement)
{
    size_t paths = 0;
    if (pv_get(&reuse->locators, group) == key && pv_get(&reuse->parents, group) == body)
    {
        return LITRYN_OK;
    }
    litryn_result status =
        pv_put(reuse->domain, &reuse->locators, group, key, (size_t)group + 1, &paths);
    if (status == LITRYN_OK)
    {
        status = pv_put(reuse->domain, &reuse->parents, group, body, (size_t)group + 1, &paths);
    }
    if (status == LITRYN_OK && measurement != NULL)
    {
        ++measurement->origin_locators_changed;
        metric_add(&measurement->origin_placement_paths_created, paths);
    }
    return status;
}

/* The place of an item that body `body` no longer holds given up, unless another body has taken it
 * over. */
static litryn_result leave_group(litryn_authored_reuse_result *reuse, litryn_u32 group,
                                 litryn_u32 body, litryn_authored_reuse_measurement *measurement)
{
    return pv_get(&reuse->parents, group) == body ? place_group(reuse, group, 0, 0, measurement)
                                                  : LITRYN_OK;
}

litryn_result litryn_reuse_store_body_set(litryn_authored_reuse_result *reuse, litryn_u32 id,
                                          reuse_rope *items, reuse_ref content, litryn_u32 group,
                                          size_t start)
{
    if (id == 0)
    {
        if (items != NULL && !litryn_reuse_sequence_retain(items))
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_reuse_sequence_release(reuse->root_children);
        reuse->root_children = items;
        return LITRYN_OK;
    }
    reuse_body *body = NULL;
    size_t paths = 0;
    litryn_result status =
        litryn_reuse_store_body_create(reuse->domain, items, content, group, start, &body);
    if (status == LITRYN_OK)
    {
        status = pv_put(reuse->domain, &reuse->bodies, id, (litryn_u64)(uintptr_t)body,
                        (size_t)id + 1, &paths);
    }
    litryn_reuse_store_body_release(body);
    return status;
}

litryn_result litryn_reuse_store_body_add(litryn_authored_reuse_result *reuse, litryn_u32 id,
                                          reuse_body *body,
                                          litryn_authored_reuse_measurement *measurement)
{
    size_t paths = 0;
    reuse_rope_cursor cursor;
    reuse_rope_item item;
    litryn_result status = pv_put(reuse->domain, &reuse->bodies, id, (litryn_u64)(uintptr_t)body,
                                  (size_t)id + 1, &paths);
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_sequence_cursor_init(body->items, 0, &cursor);
    }
    while (status == LITRYN_OK && litryn_reuse_sequence_cursor_next(&cursor, &item) == LITRYN_OK)
    {
        status = place_group(reuse, item.group, item.order_key, id, measurement);
    }
    return status;
}

litryn_result litryn_reuse_store_body_drop(litryn_authored_reuse_result *reuse, litryn_u32 id,
                                           litryn_authored_reuse_measurement *measurement)
{
    const reuse_body *body = body_get(reuse, id);
    size_t paths = 0;
    reuse_rope_cursor cursor;
    reuse_rope_item item;
    if (body == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_reuse_sequence_cursor_init(body->items, 0, &cursor);
    while (status == LITRYN_OK && litryn_reuse_sequence_cursor_next(&cursor, &item) == LITRYN_OK)
    {
        status = leave_group(reuse, item.group, id, measurement);
    }
    return status == LITRYN_OK
               ? pv_put(reuse->domain, &reuse->bodies, id, 0, (size_t)id + 1, &paths)
               : status;
}

/* Order keys for `count` items in place of `removed` at `index` of `rope`, between the keys of the
 * items beside them: as many as were there take theirs, others are spread evenly. Where no key is
 * left between them the items around take new ones as well, as few as leave the run half as wide
 * apart as a body's first keys: *before and *after of them (else none), *low and *step the key
 * before the run and the way from one to the next. */
static litryn_result spread_keys(const reuse_domain *domain, const reuse_rope *rope, size_t index,
                                 size_t removed, reuse_rope_item *items, size_t count,
                                 size_t *before, size_t *after, litryn_u64 *low, litryn_u64 *step)
{
    const size_t total = rope == NULL ? 0 : rope->item_count;
    reuse_rope_item beside;
    *before = 0;
    *after = 0;
    if (index > total || removed > total - index)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; count == removed && i < count; ++i)
    {
        if (litryn_reuse_sequence_get(rope, index + i, &beside, NULL) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        items[i].order_key = beside.order_key;
    }
    if (count == removed)
    {
        return LITRYN_OK;
    }
    for (size_t around = 0;; around = around == 0 ? 1 : around * 2)
    {
        const size_t first = index > around ? index - around : 0;
        const size_t end = total - (index + removed) > around ? index + removed + around : total;
        const size_t run = (index - first) + count + (end - (index + removed));
        *low = 0;
        litryn_u64 high = UINT64_MAX;
        if (first != 0)
        {
            if (litryn_reuse_sequence_get(rope, first - 1, &beside, NULL) != LITRYN_OK)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            *low = beside.order_key;
        }
        if (end != total)
        {
            if (litryn_reuse_sequence_get(rope, end, &beside, NULL) != LITRYN_OK)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            high = beside.order_key;
        }
        *step = (high - *low) / ((litryn_u64)run + 1);
        if (end == total && *step > domain->order_stride)
        {
            *step = domain->order_stride; /* Nothing after it: as a body's first keys. */
        }
        const bool whole = first == 0 && end == total;
        if (*step > (around == 0 || whole ? 0 : domain->order_stride / 2))
        {
            *before = index - first;
            *after = end - (index + removed);
            return LITRYN_OK;
        }
        if (whole)
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
}

litryn_result litryn_reuse_store_splice(litryn_authored_reuse_result *reuse, litryn_u32 body,
                                        size_t index, size_t removed, reuse_rope_item *items,
                                        size_t count, const size_t *next_gap,
                                        litryn_authored_reuse_measurement *measurement)
{
    const reuse_rope *rope = body_items(reuse, body);
    const litryn_allocator allocator = reuse->domain->allocator;
    size_t before = 0;
    size_t after = 0;
    litryn_u64 low = 0;
    litryn_u64 step = 0;
    litryn_vector run = {0};
    reuse_rope *made = NULL;
    litryn_result status = spread_keys(reuse->domain, rope, index, removed, items, count, &before,
                                       &after, &low, &step);
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&run, allocator, sizeof(reuse_rope_item), alignof(reuse_rope_item));
    }
    /* The groups of the items replaced lose their places, but for those the new ones take. */
    for (size_t i = 0; status == LITRYN_OK && i < removed; ++i)
    {
        reuse_rope_item item;
        status = litryn_reuse_sequence_get(rope, index + i, &item, NULL);
        if (status == LITRYN_OK && (i >= count || items[i].group != item.group))
        {
            status = leave_group(reuse, item.group, body, measurement);
        }
    }
    /* The run made: the items given new keys before it, its own, and those after it, the first of
     * which has the gap left between them. */
    const size_t end = index + removed;
    const size_t beyond = after != 0 ? after : next_gap != NULL;
    const bool spread = step != 0;
    for (size_t i = 0; status == LITRYN_OK && i < before + count + beyond; ++i)
    {
        reuse_rope_item item;
        if (i >= before && i < before + count)
        {
            item = items[i - before];
        }
        else
        {
            status = litryn_reuse_sequence_get(
                rope, i < before ? index - before + i : end + (i - before - count), &item, NULL);
            if (status == LITRYN_OK && i == before + count && next_gap != NULL)
            {
                item.gap_before = *next_gap;
            }
        }
        const bool rekeyed = spread && i < before + count + after;
        if (rekeyed)
        {
            item.order_key = low + step * ((litryn_u64)i + 1);
        }
        if (status == LITRYN_OK && (rekeyed || (i >= before && i < before + count)))
        {
            status = place_group(reuse, item.group, item.order_key, body, measurement);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&run, &item, 1);
        }
    }
    if (status == LITRYN_OK && measurement != NULL && before + after != 0)
    {
        ++measurement->placement_rebases;
        metric_add(&measurement->placement_rebase_items, before + after);
    }
    if (status == LITRYN_OK)
    {
        status = rope == NULL ? litryn_reuse_sequence_build(reuse->domain, run.data, run.length,
                                                            &made, measurement)
                              : litryn_reuse_sequence_replace(rope, index - before,
                                                              before + removed + beyond, run.data,
                                                              run.length, &made, measurement);
    }
    if (status == LITRYN_OK)
    {
        const reuse_body *held = body_get(reuse, body);
        const reuse_body last = held == NULL ? (reuse_body){0} : *held;
        status =
            litryn_reuse_store_body_set(reuse, body, made, last.content, last.group, last.start);
    }
    litryn_reuse_sequence_release(made);
    litryn_vector_destroy(&run);
    return status;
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
    reuse->issue_count = old->issue_count;
    reuse->numbering = old->numbering;
    reuse->root = old->root;
    reuse->content = old->content;

    reuse->root_ref = old->root_ref;
    reuse->content_ref = old->content_ref;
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
    if (status == LITRYN_OK)
    {
        status = pv_share(&old->bodies, &reuse->bodies);
    }
    if (status == LITRYN_OK && old->book != NULL)
    {
        status = old->book->reference_count == SIZE_MAX ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        old->book->reference_count += status == LITRYN_OK;
        reuse->book = status == LITRYN_OK ? old->book : NULL;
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
