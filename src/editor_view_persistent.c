#include "authored_internal.h"
#include "editor_view_store.h"
#include "syntax_internal.h"

#include <stdalign.h>
#include <string.h>

#define PAGE_OWNERS 64u
#define PAGE_BUDGET 32768u
#define DIRECTORY_DEPTH 128u

typedef struct summary
{
    size_t owners, blocks, runs, width;
} summary;

typedef struct stored_mark
{
    litryn_authored_profile_mark_value value;
    bool has_supplier;
    litryn_authored_locator supplier;
    litryn_authored_origin origin; /* Owner-relative, when present. */
} stored_mark;

typedef struct stored_run
{
    litryn_authored_locator text;
    size_t fragment_index;
    size_t suppressed_prefix, suppressed_suffix;
    size_t ordinary_extension, ordinary_fragments;
    size_t line_prefix, line_prefix_fragments;
    litryn_authored_text_fragment fragment; /* Owner-relative origins. */
    stored_mark strong, emphasis, strike;
} stored_run;

typedef struct stored_owner
{
    litryn_authored_locator owner, paragraph;
    size_t gap, extent;
    size_t first_run, run_count; /* PAGE-local only. */
    bool visible, has_whole, empty, has_insertion;
    litryn_editor_view_block_kind kind;
    litryn_editor_view_unsupported_reason unsupported_reason;
    litryn_authored_profile_reason profile_reason;
    litryn_authored_origin whole, insertion; /* Owner-relative. */
} stored_owner;

typedef struct presentation_domain
{
    litryn_allocator allocator;
    size_t references, fail_retain;
    litryn_editor_view_preparation_measurement measure;
} presentation_domain;

typedef struct payload_page
{
    presentation_domain *domain;
    size_t references, bytes, count, run_count;
    stored_owner *owners;
    summary *prefix; /* count + 1; immutable prefix tables. */
    stored_run *runs;
} payload_page;

typedef struct directory_node directory_node;

struct directory_node
{
    presentation_domain *domain;
    size_t references, height, leaves;
    summary total;
    bool leaf;

    union
    {
        struct
        {
            payload_page *page;
            size_t first, count, first_gap;
        } slice;

        struct
        {
            directory_node *left, *right;
        } branch;
    } as;
};

struct litryn_editor_view_store
{
    presentation_domain *domain;
    directory_node *root;
    const litryn_authored_result *result;
    size_t body_base, body_extent, trailing_gap, source_length;
    litryn_editor_view_preparation_measurement measurement;
    bool prepared;
    litryn_editor_view_update_measurement update_measurement;
    litryn_editor_view_replacement replacement;
};

struct litryn_editor_view_test_slice
{
    presentation_domain *domain;
    directory_node *root;
    const litryn_authored_result *result;
};

typedef struct staged_owner
{
    stored_owner record;
    size_t absolute_start, donor_run;
} staged_owner;

typedef struct location
{
    const directory_node *leaf;
    size_t owner;
    summary prefix;
} location;

static bool add_size(size_t a, size_t b, size_t *out)
{
    if (a > SIZE_MAX - b)
    {
        return false;
    }
    *out = a + b;
    return true;
}

static bool add_summary(summary a, summary b, summary *out)
{
    return add_size(a.owners, b.owners, &out->owners) &&
           add_size(a.blocks, b.blocks, &out->blocks) && add_size(a.runs, b.runs, &out->runs) &&
           add_size(a.width, b.width, &out->width);
}

static bool equal_summary(summary a, summary b)
{
    return a.owners == b.owners && a.blocks == b.blocks && a.runs == b.runs && a.width == b.width;
}

static litryn_result allocate(presentation_domain *domain, size_t bytes, void **out)
{
    if (domain->measure.allocation_calls == SIZE_MAX ||
        bytes > SIZE_MAX - domain->measure.allocated_bytes ||
        bytes > SIZE_MAX - domain->measure.live_bytes)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_result status = litryn_allocate(domain->allocator, bytes, alignof(max_align_t), out);
    if (status == LITRYN_OK)
    {
        ++domain->measure.allocation_calls;
        domain->measure.allocated_bytes += bytes;
        domain->measure.live_bytes += bytes;
    }
    return status;
}

static void deallocate(presentation_domain *domain, void *memory, size_t bytes)
{
    if (memory != NULL)
    {
        domain->measure.live_bytes -= bytes;
        litryn_deallocate(domain->allocator, memory, bytes, alignof(max_align_t));
    }
}

static litryn_result retain(presentation_domain *domain, size_t *references)
{
    if (*references == 0 || *references == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (domain->fail_retain != 0 && --domain->fail_retain == 0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (domain->measure.retain_calls == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    ++*references;
    ++domain->measure.retain_calls;
    return LITRYN_OK;
}

static void domain_release(presentation_domain *domain)
{
    if (--domain->references == 0)
    {
        const litryn_allocator allocator = domain->allocator;
        litryn_deallocate(allocator, domain, sizeof(*domain), alignof(max_align_t));
    }
}

static void page_release(payload_page *page)
{
    if (page != NULL && --page->references == 0)
    {
        deallocate(page->domain, page, page->bytes);
    }
}

static void node_release(directory_node *node)
{
    if (node == NULL || --node->references != 0)
    {
        return;
    }
    if (node->leaf)
    {
        page_release(node->as.slice.page);
    }
    else
    {
        /* Validated balanced directory height is bounded by DIRECTORY_DEPTH. */
        node_release(node->as.branch.left);
        node_release(node->as.branch.right);
    }
    deallocate(node->domain, node, sizeof(*node));
}

/* Checked packed-layout calculation. All arrays reside in the page allocation;
 * the alignment used by allocate is sufficient for these metadata types. */
static bool array_layout(size_t *bytes, size_t count, size_t size, size_t alignment, size_t *offset)
{
    const size_t padding = (alignment - *bytes % alignment) % alignment;
    if (!add_size(*bytes, padding, bytes) || count > SIZE_MAX / size)
    {
        return false;
    }
    *offset = *bytes;
    return add_size(*bytes, count * size, bytes);
}

static bool page_layout(size_t owners, size_t runs, size_t *out_bytes, size_t *owner_offset,
                        size_t *prefix_offset, size_t *run_offset)
{
    size_t bytes = sizeof(payload_page);
    if (owners == SIZE_MAX ||
        !array_layout(&bytes, owners, sizeof(stored_owner), alignof(stored_owner), owner_offset) ||
        !array_layout(&bytes, owners + 1, sizeof(summary), alignof(summary), prefix_offset) ||
        !array_layout(&bytes, runs, sizeof(stored_run), alignof(stored_run), run_offset))
    {
        return false;
    }
    *out_bytes = bytes;
    return true;
}

static litryn_result locator(presentation_domain *domain, const litryn_authored_result *result,
                             litryn_authored_handle handle, bool optional,
                             litryn_authored_locator *out)
{
    if (optional && !litryn_authored_handle_is_valid(handle))
    {
        *out = (litryn_authored_locator){0};
        return LITRYN_OK;
    }
    litryn_result status = litryn_authored_locator_from_handle(result, handle, out);
    if (status == LITRYN_OK)
    {
        ++domain->measure.locator_translations;
    }
    return status;
}

static litryn_result handle(const litryn_authored_result *result, litryn_authored_locator loc,
                            bool optional, litryn_authored_handle *out)
{
    if (optional && loc.domain == NULL && loc.token == 0)
    {
        *out = litryn_authored_handle_null();
        return LITRYN_OK;
    }
    return litryn_authored_locator_to_handle(result, loc, out);
}

static bool relative_origin(presentation_domain *domain, litryn_authored_origin origin, size_t base,
                            size_t extent, litryn_authored_origin *out)
{
    if (origin.source_entry != 0 || origin.start < base || origin.start - base > extent ||
        origin.length > extent - (origin.start - base))
    {
        return false;
    }
    *out = origin;
    out->start -= base;
    ++domain->measure.origins_relativized;
    return true;
}

static bool origin_valid(litryn_authored_origin origin, size_t extent)
{
    return origin.source_entry == 0 && origin.start <= extent &&
           origin.length <= extent - origin.start;
}

static litryn_result expand_origin(litryn_authored_origin relative, size_t base,
                                   litryn_authored_origin *out)
{
    litryn_authored_origin absolute = relative;
    if (!add_size(base, relative.start, &absolute.start))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *out = absolute;
    return LITRYN_OK;
}

static litryn_result store_mark(presentation_domain *domain, const litryn_authored_result *result,
                                litryn_authored_profile_mark mark, size_t base, size_t extent,
                                stored_mark *out, bool *relative)
{
    *out = (stored_mark){.value = mark.value, .has_supplier = mark.has_supplier};
    if (!mark.has_supplier)
    {
        return LITRYN_OK;
    }
    if (!relative_origin(domain, mark.origin, base, extent, &out->origin))
    {
        *relative = false;
        return LITRYN_OK;
    }
    return locator(domain, result, mark.supplier, false, &out->supplier);
}

static litryn_result expand_mark(const litryn_authored_result *result, stored_mark mark,
                                 size_t base, litryn_authored_profile_mark *out)
{
    *out = (litryn_authored_profile_mark){.value = mark.value, .has_supplier = mark.has_supplier};
    if (!mark.has_supplier)
    {
        /* Canonical absent suppliers are null handles, not zero handles. */
        out->supplier = litryn_authored_handle_null();
        return LITRYN_OK;
    }
    litryn_result status = handle(result, mark.supplier, false, &out->supplier);
    return status == LITRYN_OK ? expand_origin(mark.origin, base, &out->origin) : status;
}

static litryn_result owner_envelope(const litryn_authored_result *result,
                                    litryn_authored_handle owner, litryn_authored_origin *out,
                                    bool *found)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, owner, &info);
    *found = false;
    for (size_t i = 0; status == LITRYN_OK && i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(result, owner, i, &origin);
        if (status == LITRYN_OK && origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *found = true;
            *out = origin;
            break;
        }
    }
    return status;
}

static bool slice_summary(const payload_page *page, size_t first, size_t count, size_t gap,
                          summary *out)
{
    if (count == 0 || first >= page->count || count > page->count - first)
    {
        return false;
    }
    const summary a = page->prefix[first];
    const summary b = page->prefix[first + count];
    const size_t old_gap = page->owners[first].gap;
    if (b.width < a.width || b.width - a.width < old_gap)
    {
        return false;
    }
    *out = (summary){.owners = count,
                     .blocks = b.blocks - a.blocks,
                     .runs = b.runs - a.runs,
                     .width = b.width - a.width - old_gap};
    return add_size(out->width, gap, &out->width);
}

static litryn_result make_leaf(presentation_domain *domain, payload_page *page, size_t first,
                               size_t count, size_t gap, directory_node **out)
{
    summary total;
    if (page->domain != domain || !slice_summary(page, first, count, gap, &total))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    directory_node *node = NULL;
    litryn_result status = allocate(domain, sizeof(*node), (void **)&node);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = retain(domain, &page->references);
    if (status != LITRYN_OK)
    {
        deallocate(domain, node, sizeof(*node));
        return status;
    }
    *node = (directory_node){
        .domain = domain, .references = 1, .height = 1, .leaves = 1, .total = total, .leaf = true};
    node->as.slice.page = page;
    node->as.slice.first = first;
    node->as.slice.count = count;
    node->as.slice.first_gap = gap;
    ++domain->measure.directory_leaves;
    domain->measure.directory_bytes += sizeof(*node);
    *out = node;
    return LITRYN_OK;
}

static litryn_result make_branch(presentation_domain *domain, directory_node *left,
                                 directory_node *right, directory_node **out)
{
    summary total;
    if (left == NULL || right == NULL || left->domain != domain || right->domain != domain)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t height = (left->height > right->height ? left->height : right->height) + 1;
    size_t leaves;
    if (height > DIRECTORY_DEPTH || !add_summary(left->total, right->total, &total) ||
        !add_size(left->leaves, right->leaves, &leaves))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    directory_node *node = NULL;
    litryn_result status = allocate(domain, sizeof(*node), (void **)&node);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = retain(domain, &left->references);
    if (status != LITRYN_OK)
    {
        deallocate(domain, node, sizeof(*node));
        return status;
    }
    status = retain(domain, &right->references);
    if (status != LITRYN_OK)
    {
        node_release(left);
        deallocate(domain, node, sizeof(*node));
        return status;
    }
    *node = (directory_node){
        .domain = domain, .references = 1, .height = height, .leaves = leaves, .total = total};
    node->as.branch.left = left;
    node->as.branch.right = right;
    ++domain->measure.directory_branches;
    domain->measure.directory_bytes += sizeof(*node);
    *out = node;
    return LITRYN_OK;
}

static litryn_result build_directory(presentation_domain *domain, directory_node *const *leaves,
                                     size_t count, directory_node **out)
{
    if (count == 0)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    if (count == 1)
    {
        litryn_result status = retain(domain, &leaves[0]->references);
        if (status == LITRYN_OK)
        {
            *out = leaves[0];
        }
        return status;
    }
    directory_node *left = NULL;
    directory_node *right = NULL;
    const size_t middle = count / 2;
    litryn_result status = build_directory(domain, leaves, middle, &left);
    if (status == LITRYN_OK)
    {
        status = build_directory(domain, leaves + middle, count - middle, &right);
    }
    if (status == LITRYN_OK)
    {
        status = make_branch(domain, left, right, out);
    }
    node_release(left);
    node_release(right);
    return status;
}

/* All inputs are borrowed; every successful output owns one retain. No old
 * node/descriptor/page is modified. Split and AVL join visit only boundary paths. */
static litryn_result keep_root(directory_node *root, directory_node **out,
                               litryn_editor_view_update_measurement *m)
{
    litryn_result status = root == NULL ? LITRYN_OK : retain(root->domain, &root->references);
    if (status == LITRYN_OK)
    {
        *out = root;
        if (root != NULL)
        {
            ++m->shared_subtrees_retained;
        }
    }
    return status;
}

static size_t node_height(const directory_node *node)
{
    return node == NULL ? 0 : node->height;
}

static litryn_result balance_roots(presentation_domain *domain, directory_node *left,
                                   directory_node *right, directory_node **out)
{
    const size_t lh = node_height(left);
    const size_t rh = node_height(right);
    directory_node *a = NULL;
    directory_node *b = NULL;
    litryn_result status;
    if (lh > rh && lh - rh > 1)
    {
        const directory_node *pivot = left;
        if (pivot->leaf || lh - rh != 2)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (node_height(pivot->as.branch.left) >= node_height(pivot->as.branch.right))
        {
            status = make_branch(domain, pivot->as.branch.right, right, &b);
            if (status == LITRYN_OK)
            {
                status = make_branch(domain, pivot->as.branch.left, b, out);
            }
        }
        else
        {
            const directory_node *middle = pivot->as.branch.right;
            status = make_branch(domain, pivot->as.branch.left, middle->as.branch.left, &a);
            if (status == LITRYN_OK)
            {
                status = make_branch(domain, middle->as.branch.right, right, &b);
            }
            if (status == LITRYN_OK)
            {
                status = make_branch(domain, a, b, out);
            }
        }
    }
    else if (rh > lh && rh - lh > 1)
    {
        const directory_node *pivot = right;
        if (pivot->leaf || rh - lh != 2)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (node_height(pivot->as.branch.right) >= node_height(pivot->as.branch.left))
        {
            status = make_branch(domain, left, pivot->as.branch.left, &a);
            if (status == LITRYN_OK)
            {
                status = make_branch(domain, a, pivot->as.branch.right, out);
            }
        }
        else
        {
            const directory_node *middle = pivot->as.branch.left;
            status = make_branch(domain, left, middle->as.branch.left, &a);
            if (status == LITRYN_OK)
            {
                status = make_branch(domain, middle->as.branch.right, pivot->as.branch.right, &b);
            }
            if (status == LITRYN_OK)
            {
                status = make_branch(domain, a, b, out);
            }
        }
    }
    else
    {
        status = make_branch(domain, left, right, out);
    }
    node_release(a);
    node_release(b);
    return status;
}

static litryn_result join_roots(presentation_domain *domain, directory_node *left,
                                directory_node *right, directory_node **out,
                                litryn_editor_view_update_measurement *m)
{
    ++m->directory_nodes_visited;
    if (left == NULL || right == NULL)
    {
        return keep_root(left == NULL ? right : left, out, m);
    }
    const size_t lh = left->height;
    const size_t rh = right->height;
    directory_node *middle = NULL;
    litryn_result status;
    if (lh > rh && lh - rh > 1)
    {
        status = join_roots(domain, left->as.branch.right, right, &middle, m);
        if (status == LITRYN_OK)
        {
            status = balance_roots(domain, left->as.branch.left, middle, out);
        }
    }
    else if (rh > lh && rh - lh > 1)
    {
        status = join_roots(domain, left, right->as.branch.left, &middle, m);
        if (status == LITRYN_OK)
        {
            status = balance_roots(domain, middle, right->as.branch.right, out);
        }
    }
    else
    {
        status = make_branch(domain, left, right, out);
    }
    node_release(middle);
    return status;
}

static litryn_result split_root(directory_node *root, size_t index, directory_node **out_left,
                                directory_node **out_right,
                                litryn_editor_view_update_measurement *m)
{
    ++m->directory_nodes_visited;
    if (root == NULL || index > root->total.owners)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    directory_node *left = NULL;
    directory_node *right = NULL;
    directory_node *a = NULL;
    directory_node *b = NULL;
    presentation_domain *domain = root->domain;
    litryn_result status;
    if (index == 0 || index == root->total.owners)
    {
        status = keep_root(root, index == 0 ? &right : &left, m);
    }
    else if (root->leaf)
    {
        payload_page *page = root->as.slice.page;
        const size_t first = root->as.slice.first;
        status = make_leaf(domain, page, first, index, root->as.slice.first_gap, &left);
        if (status == LITRYN_OK)
        {
            status = make_leaf(domain, page, first + index, root->as.slice.count - index,
                               page->owners[first + index].gap, &right);
        }
        m->page_slices_created += 2;
    }
    else if (index == root->as.branch.left->total.owners)
    {
        status = keep_root(root->as.branch.left, &left, m);
        if (status == LITRYN_OK)
        {
            status = keep_root(root->as.branch.right, &right, m);
        }
    }
    else if (index < root->as.branch.left->total.owners)
    {
        status = split_root(root->as.branch.left, index, &left, &b, m);
        if (status == LITRYN_OK)
        {
            status = join_roots(domain, b, root->as.branch.right, &right, m);
        }
    }
    else
    {
        status = split_root(root->as.branch.right, index - root->as.branch.left->total.owners, &a,
                            &right, m);
        if (status == LITRYN_OK)
        {
            status = join_roots(domain, root->as.branch.left, a, &left, m);
        }
    }
    node_release(a);
    node_release(b);
    if (status == LITRYN_OK)
    {
        *out_left = left;
        *out_right = right;
    }
    else
    {
        node_release(left);
        node_release(right);
    }
    return status;
}

static litryn_result first_gap_root(directory_node *root, size_t gap, directory_node **out,
                                    litryn_editor_view_update_measurement *m)
{
    ++m->directory_nodes_visited;
    if (root->leaf)
    {
        if (root->as.slice.first_gap == gap)
        {
            return keep_root(root, out, m);
        }
        ++m->page_slices_created;
        return make_leaf(root->domain, root->as.slice.page, root->as.slice.first,
                         root->as.slice.count, gap, out);
    }
    directory_node *left = NULL;
    litryn_result status = first_gap_root(root->as.branch.left, gap, &left, m);
    if (status == LITRYN_OK)
    {
        if (left == root->as.branch.left)
        {
            status = keep_root(root, out, m);
        }
        else
        {
            status = make_branch(root->domain, left, root->as.branch.right, out);
        }
    }
    node_release(left);
    return status;
}

static litryn_result make_page(presentation_domain *domain, const litryn_editor_view *donor,
                               const staged_owner *staged, size_t count, size_t run_count,
                               payload_page **out, bool *relative)
{
    size_t bytes;
    size_t oo;
    size_t po;
    size_t ro;
    if (!page_layout(count, run_count, &bytes, &oo, &po, &ro))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    payload_page *page = NULL;
    litryn_result status = allocate(domain, bytes, (void **)&page);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *page = (payload_page){
        .domain = domain, .references = 1, .bytes = bytes, .count = count, .run_count = run_count};
    unsigned char *memory = (unsigned char *)page;
    /* Offsets are aligned by page_layout and checked inside this allocation. */
    page->owners = (void *)(memory + oo);
    page->prefix = (void *)(memory + po);
    page->runs = (void *)(memory + ro);
    page->prefix[0] = (summary){0};
    size_t next_run = 0;
    for (size_t i = 0; status == LITRYN_OK && *relative && i < count; ++i)
    {
        page->owners[i] = staged[i].record;
        stored_owner *owner = &page->owners[i];
        owner->first_run = next_run;
        summary own = {.owners = 1, .blocks = owner->visible ? 1u : 0u, .runs = owner->run_count};
        if (!add_size(owner->gap, owner->extent, &own.width) ||
            !add_summary(page->prefix[i], own, &page->prefix[i + 1]))
        {
            status = LITRYN_ERROR_OVERFLOW;
            break;
        }
        for (size_t r = 0; status == LITRYN_OK && *relative && r < owner->run_count; ++r)
        {
            litryn_editor_view_run original;
            status = litryn_editor_view_run_at(donor, staged[i].donor_run + r, &original);
            if (status != LITRYN_OK)
            {
                break;
            }
            stored_run *run = &page->runs[next_run++];
            *run = (stored_run){.fragment_index = original.fragment_index,
                                .suppressed_prefix = original.suppressed_prefix,
                                .suppressed_suffix = original.suppressed_suffix,
                                .line_prefix = original.line_prefix,
                                .line_prefix_fragments = original.line_prefix_fragments,
                                .ordinary_extension = original.ordinary_extension,
                                .ordinary_fragments = original.ordinary_fragments,
                                .fragment = original.fragment};
            status = locator(domain, donor->result, original.text, false, &run->text);
            if (!relative_origin(domain, original.fragment.origin, staged[i].absolute_start,
                                 owner->extent, &run->fragment.origin) ||
                (original.fragment.has_secondary_origin &&
                 !relative_origin(domain, original.fragment.secondary_origin,
                                  staged[i].absolute_start, owner->extent,
                                  &run->fragment.secondary_origin)))
            {
                *relative = false;
            }
            if (status == LITRYN_OK && *relative)
            {
                status =
                    store_mark(domain, donor->result, original.strong, staged[i].absolute_start,
                               owner->extent, &run->strong, relative);
            }
            if (status == LITRYN_OK && *relative)
            {
                status =
                    store_mark(domain, donor->result, original.emphasis, staged[i].absolute_start,
                               owner->extent, &run->emphasis, relative);
            }
            if (status == LITRYN_OK && *relative)
            {
                status =
                    store_mark(domain, donor->result, original.strike, staged[i].absolute_start,
                               owner->extent, &run->strike, relative);
            }
        }
    }
    if (status != LITRYN_OK || !*relative)
    {
        page_release(page);
        return status;
    }
    ++domain->measure.payload_pages;
    domain->measure.prefix_bytes += (count + 1) * sizeof(summary);
    domain->measure.payload_bytes += bytes - (count + 1) * sizeof(summary);
    *out = page;
    return LITRYN_OK;
}

static litryn_result stage_owner(presentation_domain *domain, const litryn_editor_view *donor,
                                 litryn_authored_handle child, size_t previous_end, size_t body_end,
                                 size_t *block_index, size_t *run_index, staged_owner *out,
                                 bool *relative)
{
    litryn_authored_origin envelope;
    bool found;
    litryn_result status = owner_envelope(donor->result, child, &envelope, &found);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!found || envelope.source_entry != 0 || envelope.start < previous_end ||
        envelope.start > body_end || envelope.length > body_end - envelope.start)
    {
        *relative = false;
        return LITRYN_OK;
    }
    *out = (staged_owner){.absolute_start = envelope.start, .donor_run = *run_index};
    stored_owner *owner = &out->record;
    owner->gap = envelope.start - previous_end;
    owner->extent = envelope.length;
    status = locator(domain, donor->result, child, false, &owner->owner);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_view_block block = {0};
    if (*block_index < litryn_editor_view_block_count(donor))
    {
        status = litryn_editor_view_block_at(donor, *block_index, &block);
        if (status != LITRYN_OK)
        {
            return status;
        }
        owner->visible = litryn_authored_handle_equal(block.owner, child);
    }
    if (!owner->visible)
    {
        litryn_authored_node_info info;
        status = litryn_authored_result_node(donor->result, child, &info);
        litryn_result declaration_status = LITRYN_OK;
        if (status != LITRYN_OK)
        {
            return status;
        }
        const bool declaration = litryn_editor_view_owner_is_nonrendering(
            donor->result, child, &info, &declaration_status);
        if (declaration_status != LITRYN_OK)
        {
            return declaration_status;
        }
        if (!declaration && info.kind != LITRYN_AUTHORED_PARAGRAPH)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The canonical donor certifies an empty transparent flow emits no
         * block. Its source owner remains in the directory. */
        return LITRYN_OK;
    }
    if (block.first_run != *run_index || *run_index > litryn_editor_view_run_count(donor) ||
        block.run_count > litryn_editor_view_run_count(donor) - *run_index)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    owner->kind = block.kind;
    owner->has_whole = block.has_whole_origin;
    owner->empty = block.empty;
    owner->has_insertion = block.has_empty_insertion;
    owner->unsupported_reason = block.unsupported_reason;
    owner->profile_reason = block.profile_reason;
    owner->run_count = block.run_count;
    if (!block.has_whole_origin ||
        !relative_origin(domain, block.whole_origin, envelope.start, envelope.length,
                         &owner->whole) ||
        (block.has_empty_insertion &&
         !relative_origin(domain, block.empty_insertion, envelope.start, envelope.length,
                          &owner->insertion)))
    {
        *relative = false;
        return LITRYN_OK;
    }
    status = locator(domain, donor->result, block.paragraph, true, &owner->paragraph);
    ++*block_index;
    *run_index += block.run_count;
    ++domain->measure.blocks_consumed;
    domain->measure.runs_consumed += block.run_count;
    if (status == LITRYN_OK && *block_index < litryn_editor_view_block_count(donor))
    {
        litryn_editor_view_block next;
        status = litryn_editor_view_block_at(donor, *block_index, &next);
        if (status == LITRYN_OK && litryn_authored_handle_equal(next.owner, child))
        {
            *relative = false;
            domain->measure.reason = LITRYN_EDITOR_VIEW_PREPARATION_CROSS_PARAGRAPH_FLOW;
        }
    }
    return status;
}

static litryn_result locate(const directory_node *root, size_t index, bool runs, location *out,
                            litryn_editor_view_query_work *work)
{
    const directory_node *node = root;
    summary prefix = {0};
    if (node == NULL || index >= (runs ? node->total.runs : node->total.blocks))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (!node->leaf)
    {
        if (work != NULL)
        {
            ++work->directory_nodes;
        }
        const directory_node *left = node->as.branch.left;
        const size_t count = runs ? left->total.runs : left->total.blocks;
        if (index < count)
        {
            node = left;
        }
        else
        {
            index -= count;
            if (!add_summary(prefix, left->total, &prefix))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            node = node->as.branch.right;
        }
    }
    if (work != NULL)
    {
        ++work->directory_nodes;
    }
    const payload_page *page = node->as.slice.page;
    size_t low = node->as.slice.first;
    size_t high = low + node->as.slice.count;
    const summary start = page->prefix[low];
    while (low < high)
    {
        if (work != NULL)
        {
            ++work->page_owners;
        }
        const size_t middle = low + (high - low) / 2;
        const summary after = page->prefix[middle + 1];
        const size_t before_count = runs ? start.runs : start.blocks;
        const size_t after_count = runs ? after.runs : after.blocks;
        if (after_count - before_count > index)
        {
            high = middle;
        }
        else
        {
            low = middle + 1;
        }
    }
    const summary before = page->prefix[low];
    summary local = {.owners = low - node->as.slice.first,
                     .blocks = before.blocks - start.blocks,
                     .runs = before.runs - start.runs,
                     .width = before.width - start.width};
    if (local.owners != 0)
    {
        local.width -= page->owners[node->as.slice.first].gap;
        if (!add_size(local.width, node->as.slice.first_gap, &local.width))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
    }
    if (!add_summary(prefix, local, &prefix))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *out = (location){.leaf = node, .owner = low, .prefix = prefix};
    return LITRYN_OK;
}

static litryn_result owner_base(const litryn_editor_view_store *store, location loc, size_t *out)
{
    const stored_owner *owner = &loc.leaf->as.slice.page->owners[loc.owner];
    const size_t gap =
        loc.owner == loc.leaf->as.slice.first ? loc.leaf->as.slice.first_gap : owner->gap;
    return add_size(store->body_base, loc.prefix.width, out) && add_size(*out, gap, out)
               ? LITRYN_OK
               : LITRYN_ERROR_OVERFLOW;
}

static litryn_result expand_block(const litryn_editor_view_store *store, location loc,
                                  litryn_editor_view_block *out)
{
    const stored_owner *owner = &loc.leaf->as.slice.page->owners[loc.owner];
    litryn_editor_view_block block = {.kind = owner->kind,
                                      .has_whole_origin = owner->has_whole,
                                      .first_run = loc.prefix.runs,
                                      .run_count = owner->run_count,
                                      .empty = owner->empty,
                                      .has_empty_insertion = owner->has_insertion,
                                      .unsupported_reason = owner->unsupported_reason,
                                      .profile_reason = owner->profile_reason};
    size_t base;
    litryn_result status = owner_base(store, loc, &base);
    if (status == LITRYN_OK)
    {
        status = handle(store->result, owner->owner, false, &block.owner);
    }
    if (status == LITRYN_OK)
    {
        status = handle(store->result, owner->paragraph, true, &block.paragraph);
    }
    if (status == LITRYN_OK && owner->has_whole)
    {
        status = expand_origin(owner->whole, base, &block.whole_origin);
    }
    if (status == LITRYN_OK && owner->has_insertion)
    {
        status = expand_origin(owner->insertion, base, &block.empty_insertion);
    }
    if (status == LITRYN_OK)
    {
        *out = block;
    }
    return status;
}

size_t litryn_editor_view_store_block_count(const litryn_editor_view_store *store)
{
    return store->root == NULL ? 0 : store->root->total.blocks;
}

size_t litryn_editor_view_store_run_count(const litryn_editor_view_store *store)
{
    return store->root == NULL ? 0 : store->root->total.runs;
}

litryn_result litryn_editor_view_store_block(const litryn_editor_view_store *store, size_t index,
                                             litryn_editor_view_block *out_block)
{
    location loc;
    litryn_result status = locate(store->root, index, false, &loc, NULL);
    return status == LITRYN_OK ? expand_block(store, loc, out_block) : status;
}

static litryn_result expand_run(const litryn_editor_view_store *store, location loc,
                                size_t run_offset, litryn_editor_view_run *out_run)
{
    const stored_owner *owner = &loc.leaf->as.slice.page->owners[loc.owner];
    const stored_run *stored = &loc.leaf->as.slice.page->runs[owner->first_run + run_offset];
    litryn_editor_view_run run = {.block = loc.prefix.blocks,
                                  .fragment_index = stored->fragment_index,
                                  .suppressed_prefix = stored->suppressed_prefix,
                                  .suppressed_suffix = stored->suppressed_suffix,
                                  .line_prefix = stored->line_prefix,
                                  .line_prefix_fragments = stored->line_prefix_fragments,
                                  .ordinary_extension = stored->ordinary_extension,
                                  .ordinary_fragments = stored->ordinary_fragments,
                                  .fragment = stored->fragment};
    size_t base;
    litryn_result status = owner_base(store, loc, &base);
    if (status == LITRYN_OK)
    {
        status = handle(store->result, stored->text, false, &run.text);
    }
    if (status == LITRYN_OK)
    {
        status = expand_origin(stored->fragment.origin, base, &run.fragment.origin);
    }
    if (status == LITRYN_OK && run.fragment.has_secondary_origin)
    {
        status =
            expand_origin(stored->fragment.secondary_origin, base, &run.fragment.secondary_origin);
    }
    if (status == LITRYN_OK)
    {
        status = expand_mark(store->result, stored->strong, base, &run.strong);
    }
    if (status == LITRYN_OK)
    {
        status = expand_mark(store->result, stored->emphasis, base, &run.emphasis);
    }
    if (status == LITRYN_OK)
    {
        status = expand_mark(store->result, stored->strike, base, &run.strike);
    }
    if (status == LITRYN_OK)
    {
        *out_run = run;
    }
    return status;
}

litryn_result litryn_editor_view_store_run(const litryn_editor_view_store *store, size_t index,
                                           litryn_editor_view_run *out_run)
{
    location loc;
    litryn_result status = locate(store->root, index, true, &loc, NULL);
    return status == LITRYN_OK ? expand_run(store, loc, index - loc.prefix.runs, out_run) : status;
}

litryn_result litryn_editor_view_query_run(const litryn_editor_view *view, size_t index,
                                           litryn_editor_view_run *out_run,
                                           litryn_editor_view_query_work *out_work)
{
    litryn_editor_view_query_work work = {0};
    litryn_result status;
    if (view == NULL || out_run == NULL || out_work == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (view->store == NULL)
    {
        status = litryn_editor_view_run_at(view, index, out_run);
    }
    else
    {
        location loc;
        status = locate(view->store->root, index, true, &loc, &work);
        if (status == LITRYN_OK)
        {
            status = expand_run(view->store, loc, index - loc.prefix.runs, out_run);
        }
    }
    if (status == LITRYN_OK)
    {
        *out_work = work;
    }
    return status;
}

litryn_result litryn_editor_view_query_block(const litryn_editor_view *view, size_t index,
                                             litryn_editor_view_block *out_block,
                                             litryn_editor_view_query_work *out_work)
{
    litryn_editor_view_query_work work = {0};
    litryn_result status;
    if (view == NULL || out_block == NULL || out_work == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (view->store == NULL)
    {
        status = litryn_editor_view_block_at(view, index, out_block);
    }
    else
    {
        location loc;
        status = locate(view->store->root, index, false, &loc, &work);
        if (status == LITRYN_OK)
        {
            status = expand_block(view->store, loc, out_block);
        }
    }
    if (status == LITRYN_OK)
    {
        *out_work = work;
    }
    return status;
}

static litryn_result check_mark(const litryn_authored_result *result, stored_mark mark,
                                size_t extent)
{
    litryn_authored_handle ignored;
    if (mark.value < LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED ||
        mark.value > LITRYN_AUTHORED_PROFILE_MARK_TRUE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (mark.has_supplier)
    {
        return origin_valid(mark.origin, extent) ? handle(result, mark.supplier, false, &ignored)
                                                 : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return mark.supplier.domain == NULL && mark.supplier.token == 0 ? LITRYN_OK
                                                                    : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result check_page(const payload_page *page, const litryn_authored_result *result,
                                size_t first, size_t count)
{
    if (page == NULL || page->references == 0 || page->count == 0 || page->count > PAGE_OWNERS ||
        first >= page->count || count == 0 || count > page->count - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t bytes;
    size_t oo;
    size_t po;
    size_t ro;
    if (!page_layout(page->count, page->run_count, &bytes, &oo, &po, &ro) || bytes != page->bytes ||
        (const unsigned char *)page->owners != (const unsigned char *)page + oo ||
        (const unsigned char *)page->prefix != (const unsigned char *)page + po ||
        (const unsigned char *)page->runs != (const unsigned char *)page + ro ||
        !equal_summary(page->prefix[0], (summary){0}))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    summary total = {0};
    for (size_t i = 0; i < page->count; ++i)
    {
        const stored_owner *owner = &page->owners[i];
        litryn_authored_handle h;
        const bool selected = i >= first && i - first < count;
        litryn_result status = selected ? handle(result, owner->owner, false, &h) : LITRYN_OK;
        if (status != LITRYN_OK || owner->first_run != total.runs || total.runs > page->run_count ||
            owner->run_count > page->run_count - total.runs ||
            (!owner->visible && owner->run_count != 0) ||
            (owner->visible && (!owner->has_whole || !origin_valid(owner->whole, owner->extent))) ||
            (owner->has_insertion && !origin_valid(owner->insertion, owner->extent)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        status = selected ? handle(result, owner->paragraph, true, &h) : LITRYN_OK;
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (size_t r = 0; r < owner->run_count; ++r)
        {
            const stored_run *run = &page->runs[owner->first_run + r];
            size_t fragments;
            if (run->line_prefix > run->fragment.origin.start ||
                run->line_prefix_fragments > run->fragment_index ||
                (run->line_prefix != 0 && run->fragment.kind != LITRYN_AUTHORED_TEXT_HARD_BREAK) ||
                run->suppressed_prefix > run->fragment.origin.length ||
                run->suppressed_suffix >= run->fragment.origin.length - run->suppressed_prefix ||
                ((run->suppressed_prefix != 0 || run->suppressed_suffix != 0) &&
                 run->fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES) ||
                !origin_valid(run->fragment.origin, owner->extent) ||
                run->ordinary_extension >
                    owner->extent - run->fragment.origin.start - run->fragment.origin.length ||
                (run->fragment.has_secondary_origin &&
                 !origin_valid(run->fragment.secondary_origin, owner->extent)) ||
                (run->strong.has_supplier && !origin_valid(run->strong.origin, owner->extent)) ||
                (run->emphasis.has_supplier &&
                 !origin_valid(run->emphasis.origin, owner->extent)) ||
                (run->strike.has_supplier && !origin_valid(run->strike.origin, owner->extent)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (!selected)
            {
                continue; /* Unselected immutable payload may name retired members. */
            }
            status = handle(result, run->text, false, &h);
            if (status != LITRYN_OK ||
                litryn_authored_result_text_fragment_count(result, h, &fragments) != LITRYN_OK ||
                run->fragment_index >= fragments ||
                run->ordinary_fragments >= fragments - run->fragment_index ||
                !origin_valid(run->fragment.origin, owner->extent) ||
                run->ordinary_extension >
                    owner->extent - run->fragment.origin.start - run->fragment.origin.length ||
                (run->fragment.has_secondary_origin &&
                 !origin_valid(run->fragment.secondary_origin, owner->extent)) ||
                check_mark(result, run->strong, owner->extent) != LITRYN_OK ||
                check_mark(result, run->emphasis, owner->extent) != LITRYN_OK ||
                check_mark(result, run->strike, owner->extent) != LITRYN_OK)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        summary own = {.owners = 1, .blocks = owner->visible ? 1u : 0u, .runs = owner->run_count};
        if (!add_size(owner->gap, owner->extent, &own.width) || !add_summary(total, own, &total))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        if (!equal_summary(total, page->prefix[i + 1]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return total.runs == page->run_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result check_node(const directory_node *node, presentation_domain *domain,
                                const litryn_authored_result *result, size_t depth)
{
    if (node == NULL || node->domain != domain || node->references == 0 ||
        depth >= DIRECTORY_DEPTH || node->height == 0 || node->height > DIRECTORY_DEPTH)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    summary expected;
    if (node->leaf)
    {
        const payload_page *page = node->as.slice.page;
        if (node->height != 1 || node->leaves != 1 || page == NULL || page->domain != domain ||
            check_page(page, result, node->as.slice.first, node->as.slice.count) != LITRYN_OK ||
            !slice_summary(page, node->as.slice.first, node->as.slice.count,
                           node->as.slice.first_gap, &expected))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else
    {
        const directory_node *left = node->as.branch.left;
        const directory_node *right = node->as.branch.right;
        litryn_result status = check_node(left, domain, result, depth + 1);
        if (status == LITRYN_OK)
        {
            status = check_node(right, domain, result, depth + 1);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        const size_t lh = left->height;
        const size_t rh = right->height;
        size_t leaves;
        if ((lh > rh ? lh - rh : rh - lh) > 1 || node->height != (lh > rh ? lh : rh) + 1 ||
            !add_size(left->leaves, right->leaves, &leaves) || node->leaves != leaves ||
            !add_summary(left->total, right->total, &expected))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return equal_summary(node->total, expected) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result check_store(const litryn_editor_view_store *store)
{
    if (store == NULL || store->domain == NULL || store->domain->references == 0 ||
        !litryn_authored_result_has_locators(store->result) ||
        store->body_base > store->source_length ||
        store->body_extent > store->source_length - store->body_base)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t width = store->root == NULL ? 0 : store->root->total.width;
    if (width > store->body_extent || store->trailing_gap != store->body_extent - width)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        store->root == NULL ? LITRYN_OK : check_node(store->root, store->domain, store->result, 0);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
    status = litryn_authored_profile_root_content(store->result, &body, &body_origin);
    litryn_authored_node_info body_info;
    if (status != LITRYN_OK || body_origin.start != store->body_base ||
        body_origin.length != store->body_extent || body_origin.source_entry != 0 ||
        litryn_authored_result_node(store->result, body, &body_info) != LITRYN_OK ||
        body_info.child_count != (store->root == NULL ? 0 : store->root->total.owners))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const directory_node *pending[DIRECTORY_DEPTH];
    size_t depth = 0;
    size_t owner_index = 0;
    size_t source_prefix = store->body_base;
    if (store->root != NULL)
    {
        pending[depth++] = store->root;
    }
    while (depth != 0)
    {
        const directory_node *node = pending[--depth];
        while (!node->leaf)
        {
            if (depth == DIRECTORY_DEPTH)
            {
                return LITRYN_ERROR_LIMIT;
            }
            pending[depth++] = node->as.branch.right;
            node = node->as.branch.left;
        }
        const payload_page *page = node->as.slice.page;
        for (size_t i = node->as.slice.first; i < node->as.slice.first + node->as.slice.count; ++i)
        {
            const stored_owner *owner = &page->owners[i];
            litryn_authored_handle actual;
            litryn_authored_handle expected;
            if (handle(store->result, owner->owner, false, &actual) != LITRYN_OK ||
                litryn_authored_result_child(store->result, body, owner_index++, &expected) !=
                    LITRYN_OK ||
                !litryn_authored_handle_equal(actual, expected))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t gap = i == node->as.slice.first ? node->as.slice.first_gap : owner->gap;
            size_t base;
            if (!add_size(source_prefix, gap, &base))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            litryn_authored_origin envelope;
            bool found;
            status = owner_envelope(store->result, actual, &envelope, &found);
            if (status != LITRYN_OK || !found || envelope.source_entry != 0 ||
                envelope.start != base || envelope.length != owner->extent)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (size_t r = 0; r < owner->run_count; ++r)
            {
                const stored_run *run = &page->runs[owner->first_run + r];
                litryn_authored_text_fragment fragment;
                if (handle(store->result, run->text, false, &actual) != LITRYN_OK ||
                    litryn_authored_result_text_fragment(store->result, actual, run->fragment_index,
                                                         &fragment) != LITRYN_OK ||
                    fragment.kind != run->fragment.kind || fragment.value != run->fragment.value ||
                    fragment.has_secondary_origin != run->fragment.has_secondary_origin ||
                    fragment.origin.source_entry != run->fragment.origin.source_entry ||
                    fragment.origin.start < base ||
                    fragment.origin.start - base != run->fragment.origin.start ||
                    fragment.origin.length != run->fragment.origin.length ||
                    fragment.origin.role != run->fragment.origin.role ||
                    fragment.origin.occurrence != run->fragment.origin.occurrence)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (fragment.has_secondary_origin &&
                    (fragment.secondary_origin.source_entry !=
                         run->fragment.secondary_origin.source_entry ||
                     fragment.secondary_origin.start < base ||
                     fragment.secondary_origin.start - base !=
                         run->fragment.secondary_origin.start ||
                     fragment.secondary_origin.length != run->fragment.secondary_origin.length ||
                     fragment.secondary_origin.role != run->fragment.secondary_origin.role ||
                     fragment.secondary_origin.occurrence !=
                         run->fragment.secondary_origin.occurrence))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            if (!add_size(base, owner->extent, &source_prefix))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
        }
    }
    return LITRYN_OK;
}

void litryn_editor_view_store_destroy(litryn_editor_view_store *store)
{
    if (store == NULL)
    {
        return;
    }
    presentation_domain *domain = store->domain;
    node_release(store->root);
    deallocate(domain, store, sizeof(*store));
    domain_release(domain);
}

litryn_result
litryn_editor_view_store_prepare(litryn_allocator allocator, const litryn_editor_view *donor,
                                 size_t fail_retain, litryn_editor_view_store **out_store,
                                 litryn_editor_view_preparation_measurement *out_measure)
{
    litryn_editor_view_preparation_measurement unsupported = {
        .disposition = LITRYN_EDITOR_VIEW_NOT_PREPARED,
        .reason = LITRYN_EDITOR_VIEW_PREPARATION_FLAT_AUTHORED};
    if (litryn_editor_view_recovery_count(donor) != 0)
    {
        unsupported.reason = LITRYN_EDITOR_VIEW_PREPARATION_RECOVERY;
        *out_measure = unsupported;
        return LITRYN_OK;
    }
    if (!litryn_authored_result_has_locators(donor->result))
    {
        *out_measure = unsupported;
        return LITRYN_OK;
    }
    if (donor->store != NULL)
    {
        unsupported.reason = LITRYN_EDITOR_VIEW_PREPARATION_ALREADY_PREPARED;
        *out_measure = unsupported;
        return LITRYN_OK;
    }
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
    litryn_result status = litryn_authored_profile_root_content(donor->result, &body, &body_origin);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (body_origin.source_entry != 0)
    {
        unsupported.reason = LITRYN_EDITOR_VIEW_PREPARATION_BODY_UNSUPPORTED;
        *out_measure = unsupported;
        return LITRYN_OK;
    }
    if (body_origin.start > donor->source_length ||
        body_origin.length > donor->source_length - body_origin.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    presentation_domain *domain = NULL;
    status = litryn_allocate(allocator, sizeof(*domain), alignof(max_align_t), (void **)&domain);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *domain =
        (presentation_domain){.allocator = allocator, .references = 1, .fail_retain = fail_retain};
    domain->measure.disposition = LITRYN_EDITOR_VIEW_PREPARED;
    domain->measure.allocation_calls = 1;
    domain->measure.allocated_bytes = sizeof(*domain);
    domain->measure.live_bytes = sizeof(*domain);
    litryn_editor_view_store *store = NULL;
    status = allocate(domain, sizeof(*store), (void **)&store);
    if (status != LITRYN_OK)
    {
        domain_release(domain);
        return status;
    }
    *store = (litryn_editor_view_store){.domain = domain,
                                        .prepared = true,
                                        .result = donor->result,
                                        .body_base = body_origin.start,
                                        .body_extent = body_origin.length,
                                        .source_length = donor->source_length};
    litryn_vector leaves = {0};
    status =
        litryn_vector_init(&leaves, allocator, sizeof(directory_node *), alignof(directory_node *));
    litryn_authored_node_info body_info;
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(donor->result, body, &body_info);
    }
    size_t next_owner = 0;
    size_t block = 0;
    size_t run = 0;
    size_t previous_end = body_origin.start;
    bool relative = true;
    const size_t body_end = body_origin.start + body_origin.length;
    while (status == LITRYN_OK && relative && next_owner < body_info.child_count)
    {
        staged_owner staged[PAGE_OWNERS];
        size_t count = 0;
        size_t runs = 0;
        while (status == LITRYN_OK && relative && count < PAGE_OWNERS &&
               next_owner < body_info.child_count)
        {
            litryn_authored_handle child;
            status = litryn_authored_result_child(donor->result, body, next_owner, &child);
            if (status == LITRYN_OK)
            {
                status = stage_owner(domain, donor, child, previous_end, body_end, &block, &run,
                                     &staged[count], &relative);
            }
            if (status != LITRYN_OK || !relative)
            {
                break;
            }
            previous_end = staged[count].absolute_start + staged[count].record.extent;
            if (!add_size(runs, staged[count].record.run_count, &runs))
            {
                status = LITRYN_ERROR_OVERFLOW;
                break;
            }
            ++count;
            ++next_owner;
            ++domain->measure.owners_enumerated;
            size_t bytes;
            size_t oo;
            size_t po;
            size_t ro;
            if (!page_layout(count, runs, &bytes, &oo, &po, &ro))
            {
                status = LITRYN_ERROR_OVERFLOW;
                break;
            }
            /* A soft budget; the final complete owner may make a page larger.
             * No owner is split into separately allocated tiny objects. */
            if (bytes >= PAGE_BUDGET)
            {
                break;
            }
        }
        payload_page *page = NULL;
        directory_node *leaf = NULL;
        if (status == LITRYN_OK && relative)
        {
            status = make_page(domain, donor, staged, count, runs, &page, &relative);
        }
        if (status == LITRYN_OK && relative)
        {
            status = make_leaf(domain, page, 0, count, page->owners[0].gap, &leaf);
        }
        page_release(page);
        if (status == LITRYN_OK && relative)
        {
            const size_t old_capacity = leaves.capacity;
            status = litryn_vector_append(&leaves, &leaf, 1);
            if (status == LITRYN_OK && old_capacity != leaves.capacity)
            {
                ++domain->measure.allocation_calls;
                const size_t bytes = leaves.capacity * leaves.element_size;
                if (!add_size(domain->measure.allocated_bytes, bytes,
                              &domain->measure.allocated_bytes))
                {
                    status = LITRYN_ERROR_OVERFLOW;
                }
            }
            if (leaves.length != 0 && ((directory_node **)leaves.data)[leaves.length - 1] == leaf)
            {
                leaf = NULL; /* Pending vector now owns it, even if accounting failed. */
            }
        }
        node_release(leaf);
    }
    if (status == LITRYN_OK && relative &&
        (block != litryn_editor_view_block_count(donor) ||
         run != litryn_editor_view_run_count(donor)))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    directory_node *built = NULL;
    if (status == LITRYN_OK && relative)
    {
        status = build_directory(domain, leaves.data, leaves.length, &built);
    }
    if (status == LITRYN_OK && relative && built != NULL)
    {
        status = retain(domain, &built->references);
        if (status == LITRYN_OK)
        {
            store->root = built;
        }
    }
    node_release(built);
    for (size_t i = 0; i < leaves.length; ++i)
    {
        node_release(((directory_node **)leaves.data)[i]);
    }
    litryn_vector_destroy(&leaves);
    store->trailing_gap = body_end - previous_end;
    if (status == LITRYN_OK && relative)
    {
        status = check_store(store);
    }
    if (status != LITRYN_OK || !relative)
    {
        unsupported = domain->measure;
        unsupported.disposition = LITRYN_EDITOR_VIEW_NOT_PREPARED;
        if (unsupported.reason != LITRYN_EDITOR_VIEW_PREPARATION_CROSS_PARAGRAPH_FLOW)
        {
            unsupported.reason = LITRYN_EDITOR_VIEW_PREPARATION_ORIGIN_NOT_RELATIVE;
        }
        litryn_editor_view_store_destroy(store);
        if (status == LITRYN_OK)
        {
            *out_measure = unsupported;
        }
        return status;
    }
    store->measurement = domain->measure;
    store->measurement.directory_height = store->root == NULL ? 0 : store->root->height;
    *out_measure = store->measurement;
    *out_store = store;
    return LITRYN_OK;
}

bool litryn_editor_view_is_persistent(const litryn_editor_view *view)
{
    return view != NULL && view->store != NULL;
}

litryn_editor_view_preparation_measurement
litryn_editor_view_preparation_measure(const litryn_editor_view *view)
{
    if (!litryn_editor_view_is_persistent(view) || !view->store->prepared)
    {
        return (litryn_editor_view_preparation_measurement){0};
    }
    litryn_editor_view_preparation_measurement measure = view->store->measurement;
    ++measure.allocation_calls;
    measure.allocated_bytes += sizeof(*view);
    measure.live_bytes += sizeof(*view);
    return measure;
}

litryn_result litryn_editor_view_persistent_check(const litryn_editor_view *view)
{
    return litryn_editor_view_is_persistent(view) ? check_store(view->store)
                                                  : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_editor_view_source_upper_bound(const litryn_editor_view *view, size_t position,
                                                    size_t *out_upper,
                                                    litryn_editor_view_query_work *out_work)
{
    if (view == NULL || out_upper == NULL || position > view->source_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_view_query_work work = {0};
    size_t upper = 0;
    if (view->store == NULL)
    {
        size_t low = 0;
        size_t high = litryn_editor_view_block_count(view);
        while (low < high)
        {
            const size_t middle = low + (high - low) / 2;
            litryn_editor_view_block block;
            litryn_result status = litryn_editor_view_block_at(view, middle, &block);
            ++work.page_owners;
            if (status != LITRYN_OK || !block.has_whole_origin ||
                block.whole_origin.source_entry != 0 ||
                block.whole_origin.start > view->source_length ||
                block.whole_origin.length > view->source_length - block.whole_origin.start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (block.whole_origin.start <= position)
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
        upper = low;
    }
    else
    {
        const litryn_editor_view_store *store = view->store;
        const directory_node *node = store->root;
        size_t prefix = store->body_base;
        if (position >= prefix)
        {
            while (node != NULL && !node->leaf)
            {
                ++work.directory_nodes;
                const directory_node *left = node->as.branch.left;
                size_t boundary;
                if (!add_size(prefix, left->total.width, &boundary))
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
                if (position < boundary)
                {
                    node = left;
                }
                else
                {
                    upper += left->total.blocks;
                    prefix = boundary;
                    node = node->as.branch.right;
                }
            }
            if (node != NULL)
            {
                ++work.directory_nodes;
                const payload_page *page = node->as.slice.page;
                for (size_t i = node->as.slice.first;
                     i < node->as.slice.first + node->as.slice.count; ++i)
                {
                    ++work.page_owners;
                    const stored_owner *owner = &page->owners[i];
                    const size_t gap =
                        i == node->as.slice.first ? node->as.slice.first_gap : owner->gap;
                    size_t start;
                    if (!add_size(prefix, gap, &start))
                    {
                        return LITRYN_ERROR_OVERFLOW;
                    }
                    size_t whole_start = start;
                    if (owner->visible && !add_size(start, owner->whole.start, &whole_start))
                    {
                        return LITRYN_ERROR_OVERFLOW;
                    }
                    if (whole_start > position)
                    {
                        break;
                    }
                    upper += owner->visible ? 1u : 0u;
                    if (!add_size(start, owner->extent, &prefix))
                    {
                        return LITRYN_ERROR_OVERFLOW;
                    }
                }
            }
        }
    }
    *out_upper = upper;
    if (out_work != NULL)
    {
        *out_work = work;
    }
    return LITRYN_OK;
}

static litryn_result cursor_leaf(litryn_editor_view_audit_cursor *cursor)
{
    if (cursor->leaf != NULL)
    {
        return LITRYN_OK;
    }
    if (cursor->depth == 0)
    {
        return LITRYN_OK;
    }
    const directory_node *node = cursor->pending[--cursor->depth];
    while (!node->leaf)
    {
        if (cursor->depth == DIRECTORY_DEPTH)
        {
            return LITRYN_ERROR_LIMIT;
        }
        cursor->pending[cursor->depth++] = node->as.branch.right;
        node = node->as.branch.left;
    }
    cursor->leaf = node;
    cursor->owner = 0;
    return LITRYN_OK;
}

litryn_result litryn_editor_view_audit_begin(const litryn_editor_view *view,
                                             litryn_editor_view_audit_cursor *out_cursor)
{
    if (view == NULL || out_cursor == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_cursor = (litryn_editor_view_audit_cursor){.view = view};
    if (view->store != NULL && view->store->root != NULL)
    {
        out_cursor->pending[out_cursor->depth++] = view->store->root;
    }
    return LITRYN_OK;
}

static litryn_result advance_owner(litryn_editor_view_audit_cursor *cursor)
{
    const directory_node *node = cursor->leaf;
    const stored_owner *owner = &node->as.slice.page->owners[node->as.slice.first + cursor->owner];
    const size_t gap = cursor->owner == 0 ? node->as.slice.first_gap : owner->gap;
    size_t width;
    if (!add_size(gap, owner->extent, &width) ||
        !add_size(cursor->source_prefix, width, &cursor->source_prefix) ||
        !add_size(cursor->run_prefix, owner->run_count, &cursor->run_prefix))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    cursor->block_prefix += owner->visible ? 1u : 0u;
    ++cursor->owner;
    cursor->run = 0;
    if (cursor->owner == node->as.slice.count)
    {
        cursor->leaf = NULL;
    }
    return LITRYN_OK;
}

litryn_result litryn_editor_view_audit_next(litryn_editor_view_audit_cursor *cursor,
                                            bool *out_available,
                                            litryn_editor_view_block *out_block)
{
    if (cursor == NULL || cursor->view == NULL || out_available == NULL || out_block == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (cursor->view->store == NULL)
    {
        *out_available = cursor->owner < litryn_editor_view_block_count(cursor->view);
        return *out_available
                   ? litryn_editor_view_block_at(cursor->view, cursor->owner++, out_block)
                   : LITRYN_OK;
    }
    for (;;)
    {
        litryn_result status = cursor_leaf(cursor);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (cursor->leaf == NULL)
        {
            *out_available = false;
            return LITRYN_OK;
        }
        const directory_node *node = cursor->leaf;
        const size_t index = node->as.slice.first + cursor->owner;
        const bool visible = node->as.slice.page->owners[index].visible;
        if (visible)
        {
            location loc = {.leaf = node,
                            .owner = index,
                            .prefix = {.blocks = cursor->block_prefix,
                                       .runs = cursor->run_prefix,
                                       .width = cursor->source_prefix}};
            status = expand_block(cursor->view->store, loc, out_block);
        }
        if (status == LITRYN_OK)
        {
            status = advance_owner(cursor);
        }
        if (status != LITRYN_OK || visible)
        {
            *out_available = visible && status == LITRYN_OK;
            return status;
        }
    }
}

/* Block and run cursors are separate traversal instances; never mix their next
 * operations. Each iterates linearly without a snapshot-owned mutable cache. */
litryn_result litryn_editor_view_audit_next_run(litryn_editor_view_audit_cursor *cursor,
                                                bool *out_available,
                                                litryn_editor_view_run *out_run)
{
    if (cursor == NULL || cursor->view == NULL || out_available == NULL || out_run == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (cursor->view->store == NULL)
    {
        *out_available = cursor->run < litryn_editor_view_run_count(cursor->view);
        return *out_available ? litryn_editor_view_run_at(cursor->view, cursor->run++, out_run)
                              : LITRYN_OK;
    }
    for (;;)
    {
        litryn_result status = cursor_leaf(cursor);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (cursor->leaf == NULL)
        {
            *out_available = false;
            return LITRYN_OK;
        }
        const directory_node *node = cursor->leaf;
        const size_t index = node->as.slice.first + cursor->owner;
        const stored_owner *owner = &node->as.slice.page->owners[index];
        if (cursor->run < owner->run_count)
        {
            location loc = {
                .leaf = node,
                .owner = index,
                .prefix = {.width = cursor->source_prefix, .blocks = cursor->block_prefix}};
            litryn_editor_view_run run;
            status = expand_run(cursor->view->store, loc, cursor->run, &run);
            if (status != LITRYN_OK)
            {
                return status;
            }
            ++cursor->run;
            *out_run = run;
            *out_available = true;
            return LITRYN_OK;
        }
        status = advance_owner(cursor);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
}

void litryn_editor_view_test_fail_retain(const litryn_editor_view *view, size_t ordinal)
{
    if (litryn_editor_view_is_persistent(view))
    {
        view->store->domain->fail_retain = ordinal;
    }
}

static litryn_result slice_object(presentation_domain *domain, directory_node *root,
                                  const litryn_authored_result *result,
                                  litryn_editor_view_test_slice **out)
{
    litryn_editor_view_test_slice *slice = NULL;
    litryn_result status = allocate(domain, sizeof(*slice), (void **)&slice);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = retain(domain, &domain->references);
    if (status != LITRYN_OK)
    {
        deallocate(domain, slice, sizeof(*slice));
        return status;
    }
    status = retain(domain, &root->references);
    if (status != LITRYN_OK)
    {
        domain_release(domain);
        deallocate(domain, slice, sizeof(*slice));
        return status;
    }
    *slice = (litryn_editor_view_test_slice){.domain = domain, .root = root, .result = result};
    *out = slice;
    return LITRYN_OK;
}

litryn_result litryn_editor_view_test_slice_create(const litryn_editor_view *view,
                                                   size_t first_owner, size_t owner_count,
                                                   size_t first_gap,
                                                   litryn_editor_view_test_slice **out_slice)
{
    if (!litryn_editor_view_is_persistent(view) || out_slice == NULL || owner_count == 0 ||
        view->store->root == NULL || first_owner >= view->store->root->total.owners)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const directory_node *node = view->store->root;
    while (!node->leaf)
    {
        const directory_node *left = node->as.branch.left;
        if (first_owner < left->total.owners)
        {
            node = left;
        }
        else
        {
            first_owner -= left->total.owners;
            node = node->as.branch.right;
        }
    }
    if (owner_count > node->as.slice.count - first_owner)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t first = node->as.slice.first + first_owner;
    summary total;
    if (!slice_summary(node->as.slice.page, first, owner_count, first_gap, &total))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    directory_node *slice_root = NULL;
    litryn_result status = make_leaf(view->store->domain, node->as.slice.page, first, owner_count,
                                     first_gap, &slice_root);
    if (status == LITRYN_OK)
    {
        status = slice_object(view->store->domain, slice_root, view->result, out_slice);
    }
    node_release(slice_root);
    return status;
}

litryn_result litryn_editor_view_test_slice_clone(const litryn_editor_view_test_slice *slice,
                                                  litryn_editor_view_test_slice **out_slice)
{
    if (slice == NULL || out_slice == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return slice_object(slice->domain, slice->root, slice->result, out_slice);
}

void litryn_editor_view_test_slice_destroy(litryn_editor_view_test_slice *slice)
{
    if (slice == NULL)
    {
        return;
    }
    presentation_domain *domain = slice->domain;
    node_release(slice->root);
    deallocate(domain, slice, sizeof(*slice));
    domain_release(domain);
}

litryn_result litryn_editor_view_test_slice_check(const litryn_editor_view_test_slice *slice,
                                                  litryn_editor_view_slice_info *out_info)
{
    if (slice == NULL || out_info == NULL || !slice->root->leaf)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = check_node(slice->root, slice->domain, slice->result, 0);
    if (status == LITRYN_OK)
    {
        const summary s = slice->root->total;
        *out_info = (litryn_editor_view_slice_info){.owners = s.owners,
                                                    .blocks = s.blocks,
                                                    .runs = s.runs,
                                                    .source_width = s.width,
                                                    .first_gap = slice->root->as.slice.first_gap,
                                                    .page_references =
                                                        slice->root->as.slice.page->references,
                                                    .root_references = slice->root->references};
    }
    return status;
}

litryn_result litryn_editor_view_point_work(const litryn_editor_view *view, size_t index, bool runs,
                                            litryn_editor_view_query_work *out_work)
{
    if (view == NULL || out_work == NULL ||
        index >= (runs ? litryn_editor_view_run_count(view) : litryn_editor_view_block_count(view)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_view_query_work work = {0};
    if (view->store != NULL)
    {
        location loc;
        litryn_result status = locate(view->store->root, index, runs, &loc, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    else
    {
        work.page_owners = 1;
    }
    *out_work = work;
    return LITRYN_OK;
}

litryn_result litryn_editor_view_test_adjust_width(const litryn_editor_view *view, bool corrupt)
{
    if (!litryn_editor_view_is_persistent(view) || view->store->root == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    directory_node *root = view->store->root;
    if (corrupt)
    {
        if (root->total.width == SIZE_MAX)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        ++root->total.width;
    }
    else
    {
        if (root->total.width == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        --root->total.width;
    }
    return LITRYN_OK;
}

litryn_result litryn_editor_view_test_retain_limits(const litryn_editor_view *view)
{
    if (!litryn_editor_view_is_persistent(view) || view->store->root == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    presentation_domain *domain = view->store->domain;
    directory_node *root = view->store->root;
    directory_node *leaf = root;
    while (!leaf->leaf)
    {
        leaf = leaf->as.branch.left;
    }
    payload_page *page = leaf->as.slice.page;
    size_t *counts[] = {&page->references, &root->references, &domain->references};
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i)
    {
        const size_t saved = *counts[i];
        *counts[i] = SIZE_MAX;
        litryn_result status = retain(domain, counts[i]);
        const bool unchanged = *counts[i] == SIZE_MAX;
        *counts[i] = saved;
        if (status != LITRYN_ERROR_LIMIT || !unchanged)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

static litryn_result locate_owner(const litryn_editor_view_store *store, size_t index,
                                  location *out, litryn_editor_view_update_measurement *m)
{
    const directory_node *node = store->root;
    summary prefix = {0};
    if (node == NULL || index >= node->total.owners)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (!node->leaf)
    {
        ++m->directory_nodes_visited;
        const directory_node *left = node->as.branch.left;
        if (index < left->total.owners)
        {
            node = left;
        }
        else
        {
            index -= left->total.owners;
            if (!add_summary(prefix, left->total, &prefix))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            node = node->as.branch.right;
        }
    }
    ++m->directory_nodes_visited;
    const payload_page *page = node->as.slice.page;
    const size_t first = node->as.slice.first;
    const summary a = page->prefix[first];
    const summary b = page->prefix[first + index];
    summary local = {.owners = index,
                     .blocks = b.blocks - a.blocks,
                     .runs = b.runs - a.runs,
                     .width = b.width - a.width};
    if (index != 0)
    {
        local.width -= page->owners[first].gap;
        if (!add_size(local.width, node->as.slice.first_gap, &local.width))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
    }
    if (!add_summary(prefix, local, &prefix))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *out = (location){.leaf = node, .owner = first + index, .prefix = prefix};
    return LITRYN_OK;
}

static bool replacement_shape(const litryn_editor_view *scratch,
                              const litryn_authored_presentation_facts *facts)
{
    if (litryn_editor_view_block_count(scratch) != facts->new_count)
    {
        return false;
    }
    for (size_t i = 0; i < facts->new_count; ++i)
    {
        litryn_editor_view_block block;
        if (litryn_editor_view_block_at(scratch, i, &block) != LITRYN_OK)
        {
            return false;
        }
        if (block.kind != LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH || block.empty || block.run_count == 0)
        {
            return false;
        }
    }

    return true;
}

litryn_result
litryn_editor_view_update_persistent(litryn_allocator allocator, const litryn_editor_view *old_view,
                                     const litryn_editor_view_request *current,
                                     const litryn_authored_presentation_certificate *certificate,
                                     litryn_editor_view **out_view,
                                     litryn_editor_view_update_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || old_view == NULL || current == NULL ||
        out_view == NULL || out_measurement == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_profile_validate_association(
        current->source, current->syntax, current->result, current->source_id,
        current->expected_revision, current->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_view_update_measurement m = {.mode = LITRYN_EDITOR_VIEW_NOT_APPLICABLE,
                                               .reason = LITRYN_EDITOR_VIEW_UPDATE_NO_CERTIFICATE};
    if (certificate == NULL)
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    litryn_authored_presentation_facts facts;
    status = litryn_authored_presentation_certificate_read(
        certificate, old_view->result, current->result, current->source_id, &facts);
    if (status != LITRYN_OK)
    {
        return status;
    }
    m.reason = LITRYN_EDITOR_VIEW_UPDATE_FLAT_VIEW;
    if (old_view->store == NULL)
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    const litryn_editor_view_store *old = old_view->store;
    presentation_domain *domain = old->domain;
    m.reason = LITRYN_EDITOR_VIEW_UPDATE_ALLOCATOR;
    if (allocator.user != domain->allocator.user ||
        allocator.allocate != domain->allocator.allocate ||
        allocator.deallocate != domain->allocator.deallocate)
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    const bool regional = facts.operation == LITRYN_AUTHORED_PRESENTATION_PARAGRAPH_REGION;
    if (regional && !litryn_authored_presentation_region_valid(
                        old_view->result, current->result, &facts, &m.operation_records_queried))
    {
        m.reason = LITRYN_EDITOR_VIEW_UPDATE_ORIGIN;
        *out_measurement = m;
        return LITRYN_OK;
    }
    const bool wrapper = facts.operation == LITRYN_AUTHORED_PRESENTATION_SET_WRAPPER;
    const bool replace_literal = facts.operation == LITRYN_AUTHORED_PRESENTATION_REPLACE_LITERAL;
    if ((regional || facts.operation == LITRYN_AUTHORED_PRESENTATION_DELETE) &&
        facts.source_identity != current->source)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (replace_literal && (facts.source_identity != current->source ||
                            !litryn_authored_replacement_proof_valid(
                                &facts.replacement_proof, facts.old_source, facts.new_source) ||
                            facts.replacement_proof.publication != facts.old_publication ||
                            facts.replacement_proof.body_origin.start != facts.old_body.start ||
                            facts.replacement_proof.body_origin.length != facts.old_body.length ||
                            facts.replacement_proof.paragraph.start != facts.old_envelope.start ||
                            facts.replacement_proof.paragraph.length != facts.old_envelope.length ||
                            facts.replacement_proof.change.old_start != facts.change.old_start ||
                            facts.replacement_proof.change.old_length != facts.change.old_length ||
                            facts.replacement_proof.change.new_length != facts.change.new_length ||
                            facts.replacement[0].gap != facts.old_gap ||
                            facts.replacement[0].envelope.start != facts.old_envelope.start ||
                            (facts.has_suffix ? facts.new_suffix_gap != facts.old_suffix_gap
                                              : facts.new_trailing_gap != facts.old_trailing_gap)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (wrapper &&
        (facts.source_identity != current->source ||
         !litryn_authored_wrapper_proof_valid(&facts.wrapper, facts.old_source, facts.new_source) ||
         facts.wrapper.publication != facts.old_publication ||
         facts.wrapper.paragraph.start != facts.old_envelope.start ||
         facts.wrapper.paragraph.length != facts.old_envelope.length ||
         facts.wrapper.envelope.old_start != facts.change.old_start ||
         facts.wrapper.envelope.old_length != facts.change.old_length ||
         facts.wrapper.envelope.new_length != facts.change.new_length ||
         facts.replacement[0].gap != facts.old_gap ||
         facts.replacement[0].envelope.start != facts.old_envelope.start ||
         (facts.has_suffix ? facts.new_suffix_gap != facts.old_suffix_gap
                           : facts.new_trailing_gap != facts.old_trailing_gap)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (old->result != old_view->result || old_view->source_id.value != facts.old_source.id.value ||
        old_view->revision != facts.old_source.revision || old_view->revision == UINT64_MAX ||
        old_view->revision + 1 != current->expected_revision ||
        old_view->source_length != facts.old_source.length ||
        current->expected_revision != facts.new_source.revision ||
        current->expected_length != facts.new_source.length ||
        current->syntax->publication != facts.new_publication ||
        old->body_base != facts.old_body.start || old->body_extent != facts.old_body.length ||
        old->root == NULL || facts.new_body.start != facts.old_body.start ||
        facts.new_body.start > current->expected_length ||
        facts.new_body.length > current->expected_length - facts.new_body.start ||
        old->root->total.owners != facts.owner_count || old->root->height > DIRECTORY_DEPTH ||
        ((regional ? (facts.old_count != 1u && facts.old_count != 2u) : facts.old_count != 1u) ||
         facts.owner_index >= facts.owner_count ||
         facts.old_count > facts.owner_count - facts.owner_index) ||
        (regional ? (!(facts.old_count == 1 && (facts.new_count == 1 || facts.new_count == 2)) &&
                     !(facts.old_count == 2 && facts.new_count == 1))
                  : ((facts.operation == LITRYN_AUTHORED_PRESENTATION_INSERT_LITERAL || wrapper ||
                      replace_literal || facts.operation == LITRYN_AUTHORED_PRESENTATION_DELETE)
                         ? ((facts.new_count != 1) ||
                            facts.route != LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE)
                         : (facts.operation != LITRYN_AUTHORED_PRESENTATION_PARAGRAPH_BREAK ||
                            facts.new_count != 2 ||
                            facts.route != LITRYN_AUTHORED_PARAGRAPH_BREAK_MIDDLE))) ||
        facts.has_suffix != (facts.owner_index + facts.old_count < facts.owner_count) ||
        (!facts.has_suffix && facts.old_trailing_gap != old->trailing_gap) ||
        old->root->total.width > old->body_extent ||
        old->trailing_gap != old->body_extent - old->root->total.width)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    location loc;
    status = locate_owner(old, facts.owner_index, &loc, &m);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const stored_owner *changed = &loc.leaf->as.slice.page->owners[loc.owner];
    size_t old_base;
    status = owner_base(old, loc, &old_base);
    const size_t old_gap =
        loc.owner == loc.leaf->as.slice.first ? loc.leaf->as.slice.first_gap : changed->gap;
    if (status != LITRYN_OK || !changed->visible ||
        changed->kind != LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH ||
        changed->owner.domain != facts.old_locator.domain ||
        changed->owner.token != facts.old_locator.token || old_base != facts.old_envelope.start ||
        changed->extent != facts.old_envelope.length || old_gap != facts.old_gap)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t removed_runs = changed->run_count;
    if (facts.old_count == 2)
    {
        location second;
        status = locate_owner(old, facts.owner_index + 1, &second, &m);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const stored_owner *owner = &second.leaf->as.slice.page->owners[second.owner];
        size_t base;
        status = owner_base(old, second, &base);
        const size_t gap = second.owner == second.leaf->as.slice.first
                               ? second.leaf->as.slice.first_gap
                               : owner->gap;
        if (status != LITRYN_OK || !owner->visible || owner->empty || owner->run_count == 0 ||
            owner->kind != LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH ||
            owner->owner.domain != facts.second_old.locator.domain ||
            owner->owner.token != facts.second_old.locator.token ||
            base != facts.second_old.envelope.start ||
            owner->extent != facts.second_old.envelope.length || gap != facts.second_old.gap ||
            second.prefix.blocks != loc.prefix.blocks + 1 ||
            !add_size(removed_runs, owner->run_count, &removed_runs))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (replace_literal)
    {
        const litryn_authored_replacement_proof p = facts.replacement_proof;
        litryn_authored_handle body;
        litryn_authored_handle owner;

        litryn_authored_origin origin;
        litryn_authored_text_fragment fragment;
        m.operation_records_queried += 3;
        if (litryn_authored_profile_root_content(old_view->result, &body, &origin) != LITRYN_OK ||
            !litryn_authored_handle_equal(body, p.body) ||
            litryn_authored_locator_to_handle(old_view->result, facts.old_locator, &owner) !=
                LITRYN_OK ||
            !litryn_authored_handle_equal(owner, facts.old_owner) ||
            litryn_authored_result_text_fragment(old_view->result, p.text, p.fragment_index,
                                                 &fragment) != LITRYN_OK ||
            fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES ||
            fragment.origin.source_entry != p.literal.source_entry ||
            fragment.origin.start != p.literal.start || fragment.origin.length != p.literal.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (wrapper)
    {
        size_t count;
        litryn_authored_text_fragment first;
        litryn_authored_text_fragment last;
        status =
            litryn_authored_result_text_fragment_count(old->result, facts.wrapper.text, &count);
        if (status != LITRYN_OK || count == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        status = litryn_authored_result_text_fragment(old->result, facts.wrapper.text, 0, &first);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_text_fragment(old->result, facts.wrapper.text,
                                                          count - 1, &last);
        }
        m.operation_records_queried += 3;
        if (status != LITRYN_OK || first.origin.source_entry != 0 ||
            last.origin.source_entry != 0 || first.origin.start < old_base ||
            first.origin.start > facts.wrapper.selection.start ||
            last.origin.start > old_base + changed->extent ||
            last.origin.length > old_base + changed->extent - last.origin.start ||
            facts.wrapper.selection.start + facts.wrapper.selection.length >
                last.origin.start + last.origin.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }

    if (facts.has_suffix)
    {
        location next;
        status = locate_owner(old, facts.owner_index + facts.old_count, &next, &m);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const stored_owner *owner = &next.leaf->as.slice.page->owners[next.owner];
        const size_t gap =
            next.owner == next.leaf->as.slice.first ? next.leaf->as.slice.first_gap : owner->gap;
        if (gap != facts.old_suffix_gap)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_editor_view_preparation_measurement start = domain->measure;
    litryn_editor_view *scratch = NULL;
    const litryn_authored_handle owners[2] = {facts.replacement[0].owner,
                                              facts.replacement[1].owner};
    if (facts.new_count != 0)
    {
        status = litryn_editor_view_create_owner_region(allocator, current, owners, facts.new_count,
                                                        &scratch);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (facts.new_count != 0 && scratch == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_editor_view_measurement profile =
        scratch == NULL ? (litryn_editor_view_measurement){0} : scratch->measurement;
    m.profile_projections_attempted = profile.profile_projections_attempted;
    m.profile_contexts = profile.profile_contexts_consumed;
    m.profile_events = profile.profile_events_consumed;
    m.profile_fragments = profile.profile_fragments_consumed;
    m.reason = LITRYN_EDITOR_VIEW_UPDATE_PROFILE;
    if (scratch != NULL && !replacement_shape(scratch, &facts))
    {
        litryn_editor_view_destroy(scratch);
        if (!add_size(profile.allocation_calls, profile.transient_profile_allocation_calls,
                      &m.allocation_calls) ||
            !add_size(profile.allocated_bytes, profile.transient_profile_allocated_bytes,
                      &m.allocated_bytes))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        *out_measurement = m;
        return LITRYN_OK;
    }
    staged_owner staged[2];
    size_t block = 0;
    size_t run = 0;
    bool relative = true;
    size_t previous_end =
        facts.new_count == 0 ? 0 : facts.replacement[0].envelope.start - facts.replacement[0].gap;
    for (size_t i = 0; status == LITRYN_OK && relative && i < facts.new_count; ++i)
    {
        const litryn_authored_presentation_owner owner = facts.replacement[i];
        status = stage_owner(domain, scratch, owner.owner, previous_end, current->expected_length,
                             &block, &run, &staged[i], &relative);
        if (status == LITRYN_OK && relative &&
            (staged[i].record.owner.domain != owner.locator.domain ||
             staged[i].record.owner.token != owner.locator.token ||
             staged[i].record.extent != owner.envelope.length || staged[i].record.gap != owner.gap))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous_end = owner.envelope.start + owner.envelope.length;
    }
    payload_page *page = NULL;
    directory_node *replacement = NULL;
    directory_node *prefix = NULL;
    directory_node *remainder = NULL;
    directory_node *removed = NULL;
    directory_node *suffix = NULL;
    directory_node *adjusted = NULL;
    directory_node *first = NULL;
    directory_node *root = NULL;
    litryn_editor_view_store *store = NULL;
    litryn_editor_view *view = NULL;
    if (status == LITRYN_OK && relative && facts.new_count != 0)
    {
        status = make_page(domain, scratch, staged, facts.new_count, run, &page, &relative);
    }
    if (status == LITRYN_OK && relative && facts.new_count != 0)
    {
        /* Exhaustive only for the NEW bounded payload; no shared-page audit. */
        status = check_page(page, current->result, 0, facts.new_count);
    }
    if (status == LITRYN_OK && relative && facts.new_count != 0)
    {
        status =
            make_leaf(domain, page, 0, facts.new_count, facts.replacement[0].gap, &replacement);
    }
    if (status == LITRYN_OK && relative)
    {
        status = split_root(old->root, facts.owner_index, &prefix, &remainder, &m);
    }
    if (status == LITRYN_OK && relative)
    {
        status = split_root(remainder, facts.old_count, &removed, &suffix, &m);
    }
    if (status == LITRYN_OK && relative && suffix != NULL)
    {
        status = first_gap_root(suffix, facts.new_suffix_gap, &adjusted, &m);
    }
    if (status == LITRYN_OK && relative)
    {
        status = join_roots(domain, prefix, replacement, &first, &m);
    }
    if (status == LITRYN_OK && relative)
    {
        status = join_roots(domain, first, adjusted, &root, &m);
    }
    size_t expected_runs = 0;
    size_t expected_owners = 0;
    size_t expected_blocks = 0;
    const size_t trailing_gap = facts.has_suffix ? old->trailing_gap : facts.new_trailing_gap;
    if (status == LITRYN_OK && relative &&
        (!add_size(old->root->total.runs - removed_runs, run, &expected_runs) ||
         !add_size(old->root->total.owners - facts.old_count, facts.new_count, &expected_owners) ||
         !add_size(old->root->total.blocks - facts.old_count, facts.new_count, &expected_blocks)))
    {
        status = LITRYN_ERROR_OVERFLOW;
    }
    if (status == LITRYN_OK && relative &&
        (root->total.owners != expected_owners || root->total.blocks != expected_blocks ||
         root->total.runs != expected_runs || root->total.width > facts.new_body.length ||
         facts.new_body.length - root->total.width != trailing_gap))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK && relative)
    {
        status = allocate(domain, sizeof(*store), (void **)&store);
    }
    if (status == LITRYN_OK && relative)
    {
        status = retain(domain, &domain->references);
        if (status != LITRYN_OK)
        {
            deallocate(domain, store, sizeof(*store));
            store = NULL;
        }
        else
        {
            *store = (litryn_editor_view_store){.domain = domain,
                                                .root = root,
                                                .result = current->result,
                                                .body_base = facts.new_body.start,
                                                .body_extent = facts.new_body.length,
                                                .trailing_gap = trailing_gap,
                                                .source_length = current->expected_length};
            root = NULL; /* Independently owned store adopts staged root retain. */
        }
    }
    if (status == LITRYN_OK && relative)
    {
        status =
            litryn_allocate(allocator, sizeof(*view), alignof(litryn_editor_view), (void **)&view);
    }
    node_release(root);
    node_release(first);
    node_release(adjusted);
    node_release(suffix);
    node_release(removed);
    node_release(remainder);
    node_release(prefix);
    node_release(replacement);
    page_release(page);
    litryn_editor_view_destroy(scratch);
    if (status != LITRYN_OK || !relative)
    {
        litryn_editor_view_store_destroy(store);
        if (status == LITRYN_OK)
        {
            m.reason = LITRYN_EDITOR_VIEW_UPDATE_ORIGIN;
            m.allocation_calls = domain->measure.allocation_calls - start.allocation_calls;
            m.allocated_bytes = domain->measure.allocated_bytes - start.allocated_bytes;
            m.locator_translations =
                domain->measure.locator_translations - start.locator_translations;
            m.origins_relativized = domain->measure.origins_relativized - start.origins_relativized;
            if (!add_size(m.allocation_calls, profile.allocation_calls, &m.allocation_calls) ||
                !add_size(m.allocation_calls, profile.transient_profile_allocation_calls,
                          &m.allocation_calls) ||
                !add_size(m.allocated_bytes, profile.allocated_bytes, &m.allocated_bytes) ||
                !add_size(m.allocated_bytes, profile.transient_profile_allocated_bytes,
                          &m.allocated_bytes))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            *out_measurement = m;
        }
        return status;
    }
    m.mode = LITRYN_EDITOR_VIEW_LOCAL_REUSE;
    m.reason = LITRYN_EDITOR_VIEW_UPDATE_NONE;
    m.owners_replaced = facts.old_count;
    m.owners_rebuilt = facts.new_count;
    m.blocks_rebuilt = facts.new_count;
    m.runs_rebuilt = run;
    m.owners_shared = facts.owner_count - facts.old_count;
    m.blocks_shared = old->root->total.blocks - facts.old_count;
    m.runs_shared = old->root->total.runs - removed_runs;
    m.payload_pages_allocated = domain->measure.payload_pages - start.payload_pages;
    m.shared_page_descriptors = store->root->leaves - (facts.new_count != 0 ? 1u : 0u);
    m.directory_leaves_created = domain->measure.directory_leaves - start.directory_leaves;
    m.directory_branches_created = domain->measure.directory_branches - start.directory_branches;
    /* Conservative lower bound on nodes of the final root inherited from old
     * storage: all created nodes (including discarded intermediates) are charged. */
    size_t nodes;
    size_t created;
    if (!add_size(store->root->leaves, store->root->leaves - 1, &nodes) ||
        !add_size(m.directory_leaves_created, m.directory_branches_created, &created))
    {
        litryn_editor_view_store_destroy(store);
        litryn_deallocate(allocator, view, sizeof(*view), alignof(litryn_editor_view));
        return LITRYN_ERROR_OVERFLOW;
    }
    m.shared_directory_nodes = nodes > created ? nodes - created : 0;
    m.locator_translations = domain->measure.locator_translations - start.locator_translations;
    m.origins_relativized = domain->measure.origins_relativized - start.origins_relativized;
    m.retained_calls = domain->measure.retain_calls - start.retain_calls;
    m.allocation_calls = domain->measure.allocation_calls - start.allocation_calls;
    m.allocated_bytes = domain->measure.allocated_bytes - start.allocated_bytes;
    m.live_excess = domain->measure.live_bytes - start.live_bytes;
    if (!add_size(m.allocation_calls, profile.allocation_calls, &m.allocation_calls) ||
        !add_size(m.allocation_calls, profile.transient_profile_allocation_calls,
                  &m.allocation_calls) ||
        !add_size(m.allocation_calls, 1, &m.allocation_calls) ||
        !add_size(m.allocated_bytes, profile.allocated_bytes, &m.allocated_bytes) ||
        !add_size(m.allocated_bytes, profile.transient_profile_allocated_bytes,
                  &m.allocated_bytes) ||
        !add_size(m.allocated_bytes, sizeof(*view), &m.allocated_bytes) ||
        !add_size(m.live_excess, sizeof(*view), &m.live_excess))
    {
        litryn_editor_view_store_destroy(store);
        litryn_deallocate(allocator, view, sizeof(*view), alignof(litryn_editor_view));
        return LITRYN_ERROR_OVERFLOW;
    }
    store->update_measurement = m;
    if (changed->run_count != 0 && !changed->empty && run != 0)
    {
        store->replacement = (litryn_editor_view_replacement){.valid = true,
                                                              .first_block = loc.prefix.blocks,
                                                              .old_runs = removed_runs,
                                                              .new_runs = run,
                                                              .old_blocks = facts.old_count,
                                                              .new_blocks = facts.new_count};
    }
    *view = (litryn_editor_view){.allocator = allocator,
                                 .result = current->result,
                                 .source_identity = current->source,
                                 .source_id = current->source_id,
                                 .revision = current->expected_revision,
                                 .source_length = current->expected_length,
                                 .store = store,
                                 .measurement = profile};
    view->measurement.active_children_inspected = facts.new_count;
    /* Preserve the canonical measurement convention: transient profile work
     * has separate counters. The update measurement includes both categories. */
    view->measurement.allocation_calls =
        m.allocation_calls - profile.transient_profile_allocation_calls;
    view->measurement.allocated_bytes =
        m.allocated_bytes - profile.transient_profile_allocated_bytes;
    view->measurement.live_bytes = m.live_excess;
    *out_measurement = m;
    *out_view = view;
    return LITRYN_OK;
}

litryn_editor_view_update_measurement
litryn_editor_view_update_measure(const litryn_editor_view *view)
{
    return litryn_editor_view_is_persistent(view) && !view->store->prepared
               ? view->store->update_measurement
               : (litryn_editor_view_update_measurement){
                     .mode = LITRYN_EDITOR_VIEW_NOT_APPLICABLE,
                     .reason = LITRYN_EDITOR_VIEW_UPDATE_NO_CERTIFICATE};
}

static bool contains_node(const directory_node *tree, const directory_node *needle)
{
    return tree == needle || (!tree->leaf && (contains_node(tree->as.branch.left, needle) ||
                                              contains_node(tree->as.branch.right, needle)));
}

static bool contains_page(const directory_node *tree, const payload_page *page)
{
    return tree->leaf ? tree->as.slice.page == page
                      : contains_page(tree->as.branch.left, page) ||
                            contains_page(tree->as.branch.right, page);
}

static litryn_result audit_sharing(const directory_node *old, const directory_node *current,
                                   const litryn_authored_result *result,
                                   litryn_editor_view_sharing_audit *audit)
{
    if (contains_node(old, current))
    {
        if (current->references < 2)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A shared ancestor owns its descendants: their own retain need not
         * increase. Count the whole certified immutable subtree just once. */
        audit->shared_directory_nodes += current->leaves + (current->leaves - 1);
        audit->shared_page_descriptors += current->leaves;
        audit->shared_owners += current->total.owners;
        return LITRYN_OK;
    }
    if (!current->leaf)
    {
        litryn_result status = audit_sharing(old, current->as.branch.left, result, audit);
        return status == LITRYN_OK ? audit_sharing(old, current->as.branch.right, result, audit)
                                   : status;
    }
    const payload_page *page = current->as.slice.page;
    if (contains_page(old, page))
    {
        if (page->references < 2 ||
            check_page(page, result, current->as.slice.first, current->as.slice.count) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++audit->shared_page_descriptors;
        audit->shared_owners += current->total.owners;
    }
    return LITRYN_OK;
}

litryn_result litryn_editor_view_test_sharing(const litryn_editor_view *old_view,
                                              const litryn_editor_view *new_view,
                                              litryn_editor_view_sharing_audit *out_audit)
{
    if (!litryn_editor_view_is_persistent(old_view) ||
        !litryn_editor_view_is_persistent(new_view) || out_audit == NULL ||
        old_view->store->domain != new_view->store->domain || old_view->store->root == NULL ||
        new_view->store->root == NULL || old_view->store->domain->references < 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const directory_node *root = new_view->store->root;
    litryn_editor_view_sharing_audit audit = {
        .owners = root->total.owners, .height = root->height, .page_descriptors = root->leaves};
    litryn_result status = audit_sharing(old_view->store->root, root, new_view->result, &audit);
    if (status == LITRYN_OK)
    {
        *out_audit = audit;
    }
    return status;
}

litryn_editor_view_replacement litryn_editor_view_replaced_paragraph(const litryn_editor_view *view)
{
    return litryn_editor_view_is_persistent(view) ? view->store->replacement
                                                  : (litryn_editor_view_replacement){0};
}
