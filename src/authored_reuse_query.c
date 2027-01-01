#include "authored_reuse_query.h"
#include "authored_reads.h"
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

size_t litryn_authored_reuse_issue_total(const litryn_authored_result *result)
{
    return result->reuse == NULL ? 0 : result->reuse->issue_count;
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

bool litryn_authored_reuse_related(const litryn_authored_result *a, const litryn_authored_result *b)
{
    return litryn_authored_result_has_locators(a) && litryn_authored_result_has_locators(b) &&
           a->reuse->domain == b->reuse->domain;
}

size_t litryn_authored_reuse_source_count(const litryn_authored_result *result)
{
    if (result == NULL || result->reuse == NULL)
    {
        return 0;
    }
    const reuse_book *book = viewed_book(result->reuse);
    return book == NULL ? 1 : book->file_count + 1;
}

size_t litryn_authored_reuse_main_entry(const litryn_authored_result *result)
{
    const reuse_book *book =
        result != NULL && result->reuse != NULL ? viewed_book(result->reuse) : NULL;
    return book == NULL ? 0 : book->main_entry;
}

size_t litryn_authored_reuse_file_count(const litryn_authored_result *result)
{
    const size_t sources = litryn_authored_reuse_source_count(result);
    return sources > 1 && result->reuse->book->detached ? sources - 1 : sources;
}

const litryn_source *litryn_authored_reuse_text(const litryn_authored_result *result, size_t entry)
{
    const reuse_book *book =
        result != NULL && result->reuse != NULL ? viewed_book(result->reuse) : NULL;
    return book != NULL && entry != 0 && entry <= book->file_count ? book->files[entry - 1].text
                                                                   : NULL;
}

size_t litryn_authored_reuse_node_count(const litryn_authored_result *result)
{
    return result != NULL && result->reuse != NULL ? result->reuse->node_count : 0;
}

/* Whether `ref` is a node of another file, in the edited file's own result: it says nothing of it.
 */
static bool carried(const litryn_authored_reuse_result *reuse, reuse_ref ref)
{
    const reuse_book *book =
        reuse->book != NULL && reuse->book->run_count == 0 ? reuse->book : NULL;
    bool in = false;
    for (size_t i = 0; book != NULL && !in && i < book->file_count; ++i)
    {
        in = (litryn_u32)(ref_page(ref) - book->files[i].first_page) < book->files[i].page_count;
    }
    return in;
}

bool litryn_authored_reuse_node_live(const litryn_authored_result *result, size_t index)
{
    if (result == NULL || result->reuse == NULL || index >= result->reuse->node_count)
    {
        return false;
    }
    const reuse_ref ref = pv_get(&result->reuse->forward_nodes, index);
    return ref != 0 && !carried(result->reuse, ref);
}

litryn_authored_handle litryn_authored_reuse_root(const litryn_authored_result *result)
{
    return result != NULL && result->reuse != NULL ? result->reuse->root
                                                   : litryn_authored_handle_null();
}

litryn_result litryn_authored_reuse_source(const litryn_authored_result *result, size_t index,
                                           litryn_authored_source_entry *out_entry)
{
    if (out_entry == NULL || index >= litryn_authored_reuse_source_count(result))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_entry = *source_entry(result->reuse, index);
    return LITRYN_OK;
}

litryn_result litryn_reuse_query_group_base(const litryn_authored_reuse_result *reuse,
                                            litryn_u32 group, reuse_group_place *out)
{
    reuse_group_place place = {0};
    size_t base = 0;
    litryn_u32 at = group;
    /* From the item out: its place in its body, that body's in the item it stands in, and so on. */
    for (size_t bodies = 0; bodies <= reuse->bodies.count; ++bodies)
    {
        const litryn_u64 key = pv_get(&reuse->locators, at);
        const litryn_u32 id = (litryn_u32)pv_get(&reuse->parents, at);
        const reuse_body *body = id == 0 ? NULL : body_get(reuse, id);
        reuse_rope_item item;
        size_t prefix;
        if (key == 0 || (id != 0 && body == NULL) ||
            litryn_reuse_sequence_find_key(body == NULL ? reuse->root_children : body->items, key,
                                           &item, &prefix, NULL) != LITRYN_OK ||
            item.group != at || !add_size(base, prefix, &base) ||
            !add_size(base, item.gap_before, &base) ||
            (body != NULL && !add_size(base, body->start, &base)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (bodies == 0)
        {
            place.key = key;
            place.item = item;
        }
        if (body == NULL || body->group == 0)
        {
            place.base = base;
            place.entry = body == NULL ? 0 : body->entry;
            *out = place;
            return LITRYN_OK;
        }
        at = body->group;
    }
    return LITRYN_ERROR_INVALID_ARGUMENT; /* A body inside itself. */
}

static litryn_result expand_reuse_origin(const litryn_authored_reuse_result *reuse,
                                         reuse_origin origin, litryn_authored_origin *out_origin)
{
    reuse_group_place place = {0};
    size_t start;
    size_t extent;
    if (reuse == NULL || out_origin == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (origin.group != 0)
    {
        if (litryn_reuse_query_group_base(reuse, origin.group, &place) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        extent = place.item.extent;
    }
    else
    {
        /* The document's own: over the whole file, a book's main one. */
        const reuse_book *book = viewed_book(reuse);
        place.entry = book == NULL ? 0 : book->main_entry;
        extent = source_entry(reuse, place.entry)->length;
    }
    if (origin.relative_start > extent || origin.length > extent - origin.relative_start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!add_size(place.base, origin.relative_start, &start))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *out_origin = (litryn_authored_origin){
        .source_entry = place.entry,
        .start = start,
        .length = origin.length,
        .role = origin.role,
        .occurrence = origin.occurrence,
    };
    return LITRYN_OK;
}

/* Whether a node's children are a body's items (NULL for the document's own when it has none). */
static bool in_body(const litryn_authored_reuse_result *reuse, const reuse_node *node,
                    const reuse_rope **out)
{
    const bool held = node->children.start == REUSE_BODY_CHILDREN;
    *out = held ? body_items(reuse, (litryn_u32)node->children.count) : NULL;
    return held;
}

/* The book whose root Content `node` is, of a view; NULL for any other node. */
static const reuse_book *book_of(const litryn_authored_reuse_result *reuse, const reuse_node *node)
{
    return node->children.start == REUSE_BODY_CHILDREN && node->children.count == 0
               ? viewed_book(reuse)
               : NULL;
}

size_t litryn_reuse_query_view_place(const reuse_book *book, size_t index)
{
    size_t place = 0;
    for (size_t i = 0; i < book->run_count; ++i)
    {
        const reuse_run *run = &book->runs[i];
        if (run->body == 0 && run->first <= index)
        {
            place = run->at + (index - run->first);
        }
    }
    return place;
}

size_t litryn_reuse_query_child_count(const litryn_authored_reuse_result *reuse,
                                      const reuse_node *node)
{
    const reuse_rope *items;
    return !in_body(reuse, node, &items) ? node->children.count
           : items == NULL               ? 0
                                         : items->item_count;
}

litryn_result litryn_reuse_query_body(const litryn_authored_reuse_result *reuse,
                                      litryn_authored_handle node, litryn_u32 *out)
{
    reuse_view *view;
    reuse_node *found;
    const litryn_result status =
        litryn_reuse_query_public_to_node_ref(reuse, node, NULL, &view, &found);
    if (status == LITRYN_OK)
    {
        *out = found->children.start == REUSE_BODY_CHILDREN ? (litryn_u32)found->children.count : 0;
    }
    return status;
}

bool litryn_authored_reuse_sequence(const litryn_authored_result *result,
                                    litryn_authored_handle node)
{
    litryn_u32 body = 0;
    return result != NULL && result->reuse != NULL &&
           litryn_reuse_query_body(result->reuse, node, &body) == LITRYN_OK && body != 0;
}

const litryn_authored_taken *litryn_authored_reuse_taken(const litryn_authored_taken *taken,
                                                         size_t count, litryn_authored_handle node,
                                                         size_t *out_count)
{
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const bool before = taken[middle].holds.index < node.index;
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    *out_count = 0;
    while (low + *out_count < count &&
           litryn_authored_handle_equal(taken[low + *out_count].holds, node))
    {
        ++*out_count;
    }
    return *out_count == 0 ? NULL : taken + low;
}

litryn_u32 litryn_reuse_query_above(const litryn_authored_result *result,
                                    litryn_authored_handle child, litryn_u32 flags)
{
    litryn_authored_construct_info construct;
    const bool document =
        litryn_authored_result_construct(result, child, &construct) == LITRYN_OK &&
        construct.core_form == LITRYN_AUTHORED_CORE_DOCUMENT;
    return litryn_authored_flags_above(flags, false) | (document ? REUSE_ITEM_DOCUMENT : 0);
}

litryn_result litryn_reuse_query_bytes(const litryn_authored_result *result,
                                       litryn_authored_handle node, size_t *out_start,
                                       size_t *out_end)
{
    litryn_authored_node_info info;
    bool found = false;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    for (size_t i = 0; status == LITRYN_OK && i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(result, node, i, &origin);
        const bool whole = status == LITRYN_OK && origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE &&
                           origin.occurrence == 0;
        if (status != LITRYN_OK || (!whole && i != 0))
        {
            continue;
        }
        if (origin.length > SIZE_MAX - origin.start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t end = origin.start + origin.length;
        *out_start = found && *out_start < origin.start ? *out_start : origin.start;
        *out_end = found && *out_end > end ? *out_end : end;
        found = found || whole;
    }
    return status == LITRYN_OK && info.origin_count == 0 ? LITRYN_ERROR_INVALID_ARGUMENT : status;
}

/* Node `handle` of a result that is asked `what` of it, a LITRYN_ASKED_ bit or more: a result
 * that keeps note does so here (authored_reads.h). */
static bool find_asked(const litryn_authored_result *result, litryn_authored_handle handle,
                       litryn_u32 what, reuse_view **out_view, reuse_node **out_node)
{
    if (result == NULL || result->reuse == NULL ||
        litryn_reuse_query_public_to_node_ref(result->reuse, handle, NULL, out_view, out_node) !=
            LITRYN_OK)
    {
        return false;
    }
    litryn_authored_reads_note(result->reads, handle, what);
    return true;
}

litryn_result litryn_authored_reuse_node(const litryn_authored_result *result,
                                         litryn_authored_handle handle,
                                         litryn_authored_node_info *out_info)
{
    reuse_view *view;
    reuse_node *node;
    if (out_info == NULL ||
        !find_asked(result, handle, LITRYN_ASKED_NODE | LITRYN_ASKED_COUNT, &view, &node))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_info->kind = node->kind;
    out_info->flags = node->flags;
    const reuse_book *book = book_of(result->reuse, node);
    out_info->child_count =
        book != NULL ? book->children : litryn_reuse_query_child_count(result->reuse, node);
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
    return litryn_reuse_query_ref_to_public(result->reuse, leaf->items[slot].child, out_child);
}

/* The run child `index` of a view's root Content is in, NULL past the last. */
static const reuse_run *run_at(const reuse_book *book, size_t index)
{
    size_t low = 0;
    size_t high = book->run_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        low = book->runs[middle].at <= index ? middle + 1 : low;
        high = book->runs[middle].at <= index ? high : middle;
    }
    const reuse_run *run = low == 0 ? NULL : &book->runs[low - 1];
    return run != NULL && index - run->at < run->count ? run : NULL;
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
    litryn_authored_reads_note_child(result->reads, owner, index);
    if (reader && reader->result == result && litryn_authored_handle_equal(reader->owner, owner))
    {
        const reuse_rope *leaf = reader->leaf;
        if (index >= reader->first && index - reader->first < leaf->item_count)
        {
            const reuse_ref ref = leaf->items[index - reader->first].child;
            return litryn_reuse_query_ref_to_public(result->reuse, ref, out_child);
        }
        return sequence_child(result, owner, reader->sequence, index, reader, out_child);
    }
    reuse_view *view;
    reuse_node *node;
    if (litryn_reuse_query_public_to_node_ref(result->reuse, owner, NULL, &view, &node) !=
        LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const reuse_book *book = book_of(result->reuse, node);
    if (book != NULL)
    {
        const reuse_run *run = run_at(book, index);
        return run == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                           : sequence_child(result, owner, body_items(result->reuse, run->body),
                                            run->first + (index - run->at), NULL, out_child);
    }
    const reuse_rope *items;
    if (in_body(result->reuse, node, &items))
    {
        return sequence_child(result, owner, items, index, reader, out_child);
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
    reuse_entry entry;
    if (out_entry == NULL || !find_asked(result, owner, LITRYN_ASKED_ENTRIES, &view, &node) ||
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
    reuse_reference reference;
    if (out_reference == NULL || !find_asked(result, owner, LITRYN_ASKED_SAYS, &view, &node) ||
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
    if (out_origin == NULL || !find_asked(result, owner, LITRYN_ASKED_NODE, &view, &node) ||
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
    reuse_issue issue;
    if (out_issue == NULL || !find_asked(result, owner, LITRYN_ASKED_SAYS, &view, &node) ||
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
    if (out_count == NULL || !find_asked(result, handle, LITRYN_ASKED_SAYS, &view, &node) ||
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
    reuse_fragment fragment;
    litryn_authored_origin primary;
    litryn_authored_origin secondary = {0};
    if (out_fragment == NULL || !find_asked(result, handle, LITRYN_ASKED_SAYS, &view, &node) ||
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
    if (out_info == NULL || !find_asked(result, document, LITRYN_ASKED_SAYS, &view, &node) ||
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
    litryn_u32 local = LITRYN_AUTHORED_INDEX_NONE;
    if (out_name == NULL || !find_asked(result, handle, LITRYN_ASKED_SAYS, &view, &node))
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
    if (out_info == NULL || !find_asked(result, raw, LITRYN_ASKED_SAYS, &view, &node) ||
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
    if (out_info == NULL || !find_asked(result, construct, LITRYN_ASKED_SAYS, &view, &node) ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_CONSTRUCT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_info->has_name = node->payload.construct.name != LITRYN_AUTHORED_INDEX_NONE;
    out_info->name = (litryn_authored_name){LITRYN_AUTHORED_INDEX_NONE};
    out_info->core_form = node->payload.construct.core_form;
    out_info->complete = (node->flags & LITRYN_AUTHORED_NODE_INCOMPLETE) == 0;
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
    if (out_info == NULL || !find_asked(result, number, LITRYN_ASKED_SAYS, &view, &node) ||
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
    if (out_value == NULL || !find_asked(result, scalar, LITRYN_ASKED_SAYS, &view, &node) ||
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
    if (out_operator == NULL || !find_asked(result, expression, LITRYN_ASKED_SAYS, &view, &node) ||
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
    if (out_kind == NULL || out_has_expected_byte == NULL || out_expected_byte == NULL ||
        !find_asked(result, missing, LITRYN_ASKED_SAYS, &view, &node) ||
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
    if (out_kind == NULL || !find_asked(result, invalid, LITRYN_ASKED_SAYS, &view, &node) ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_INVALID)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)view;
    *out_kind = node->payload.invalid.kind;
    return LITRYN_OK;
}

litryn_result litryn_reuse_query_between(const litryn_authored_result *result,
                                         litryn_authored_handle content, litryn_authored_range *out)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, content, &info);
    for (size_t i = 0; status == LITRYN_OK && i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(result, content, i, &origin);
        if (status == LITRYN_OK && origin.role == LITRYN_AUTHORED_ORIGIN_BODY)
        {
            *out = (litryn_authored_range){.start = origin.start, .count = origin.length};
            return LITRYN_OK;
        }
    }
    return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
}

litryn_result litryn_authored_reuse_children_before(const litryn_authored_result *result,
                                                    litryn_authored_handle owner, size_t position,
                                                    size_t *out)
{
    reuse_view *view;
    reuse_node *node = NULL;
    const reuse_rope *items;
    litryn_authored_node_info info;
    if (out == NULL || litryn_authored_result_node(result, owner, &info) != LITRYN_OK ||
        (result->reuse != NULL && litryn_reuse_query_public_to_node_ref(result->reuse, owner, NULL,
                                                                        &view, &node) != LITRYN_OK))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (node != NULL && in_body(result->reuse, node, &items))
    {
        /* From where the body's items start: the document's own at byte 0. */
        const reuse_body *body = body_get(result->reuse, (litryn_u32)node->children.count);
        size_t from = 0;
        if (body != NULL)
        {
            reuse_group_place place;
            if (litryn_reuse_query_group_base(result->reuse, body->group, &place) != LITRYN_OK)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            from = place.base + body->start; /* Inside the item. */
        }
        const size_t before =
            position <= from ? 0 : litryn_reuse_sequence_count_before(items, position - from);
        const reuse_book *book = book_of(result->reuse, node);
        *out = book == NULL || before == 0 ? before
                                           : litryn_reuse_query_view_place(book, before - 1) + 1;
        return LITRYN_OK;
    }
    size_t low = 0;
    size_t high = info.child_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        litryn_authored_child_span child;
        const litryn_result status =
            litryn_authored_reuse_child_span(result, owner, middle, &child);
        if (status != LITRYN_OK)
        {
            return status;
        }
        low = child.start < position ? middle + 1 : low;
        high = child.start < position ? high : middle;
    }
    *out = low;
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_child_span(const litryn_authored_result *result,
                                               litryn_authored_handle owner, size_t index,
                                               litryn_authored_child_span *out)
{
    litryn_authored_child_span span = {0};
    litryn_authored_node_info info;
    if (out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_result_child(result, owner, index, &span.child);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(result, span.child, &info);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_bytes(result, span.child, &span.start, &span.end);
    }
    if (status == LITRYN_OK)
    {
        span.issues = (info.flags & (LITRYN_AUTHORED_NODE_HAS_ISSUES |
                                     LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) != 0;
        *out = span;
    }
    return status;
}

litryn_result litryn_authored_reuse_own_before(const litryn_authored_result *result,
                                               litryn_authored_handle owner, size_t position,
                                               size_t *out)
{
    if (position == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The last whose span begins there or before may have its own bytes begin after it. */
    litryn_result status = litryn_authored_reuse_children_before(result, owner, position + 1, out);
    if (status == LITRYN_OK && *out != 0)
    {
        litryn_authored_handle last;
        litryn_authored_origin own = {0};
        status = litryn_authored_result_child(result, owner, *out - 1, &last);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_whole(result, last, &own);
        }
        *out -= status == LITRYN_OK && own.start >= position;
    }
    return status;
}

litryn_result litryn_authored_reuse_child_at(const litryn_authored_result *result,
                                             litryn_authored_handle owner, size_t position,
                                             size_t *index, litryn_authored_handle *child)
{
    litryn_authored_node_info info;
    if (index == NULL || child == NULL ||
        litryn_authored_result_node(result, owner, &info) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *index = info.child_count;
    *child = litryn_authored_handle_null();
    size_t at = 0;
    litryn_authored_handle first;
    litryn_authored_origin own = {0};
    litryn_result status = litryn_authored_reuse_own_before(result, owner, position, &at);
    if (status != LITRYN_OK || at == info.child_count)
    {
        return status;
    }
    status = litryn_authored_result_child(result, owner, at, &first);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_whole(result, first, &own);
    }
    if (status == LITRYN_OK && own.start == position)
    {
        *index = at;
        *child = first;
    }
    return status;
}

litryn_result litryn_authored_reuse_text_holder(const litryn_authored_result *result,
                                                litryn_authored_handle body, size_t start,
                                                size_t length, litryn_authored_child_span *out)
{
    litryn_authored_child_span at = {.child = body};
    litryn_result status = start < SIZE_MAX - length
                               ? litryn_reuse_query_bytes(result, body, &at.start, &at.end)
                               : LITRYN_ERROR_INVALID_ARGUMENT;
    for (bool inside = true; status == LITRYN_OK && inside;)
    {
        litryn_authored_child_span child = {0};
        litryn_authored_node_info info;
        size_t before = 0;
        status = litryn_authored_reuse_children_before(result, at.child, start + 1, &before);
        if (status != LITRYN_OK || before == 0)
        {
            break;
        }
        status = litryn_authored_reuse_child_span(result, at.child, before - 1, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(result, child.child, &info);
        }
        /* A mark's text stands between its delimiters; a paragraph has none. */
        inside =
            status == LITRYN_OK && (info.kind == LITRYN_AUTHORED_PARAGRAPH
                                        ? start + length <= child.end
                                        : litryn_authored_is_mark(info.kind) &&
                                              child.start < start && start + length < child.end);
        at = inside ? child : at;
    }
    *out = at;
    return status;
}

litryn_result litryn_authored_reuse_content_path(const litryn_authored_result *result, size_t start,
                                                 size_t length, litryn_vector *out)
{
    litryn_authored_body body = {.holder = litryn_authored_handle_null()};
    litryn_authored_source_entry own;
    if (out == NULL || out->element_size != sizeof(body) ||
        litryn_authored_result_root_content(result, &body.content) != LITRYN_OK ||
        litryn_authored_result_source(result, 0, &own) != LITRYN_OK || start > own.length ||
        length > own.length - start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    body.end = own.length;
    litryn_result status = litryn_vector_append(out, &body, 1);
    litryn_authored_handle at = body.content;
    for (bool inside = true; status == LITRYN_OK && inside;)
    {
        /* The child or entry of `at` around the bytes: the last one starting before them. */
        litryn_authored_node_info info;
        size_t before = 0;
        inside = false;
        status = litryn_authored_result_node(result, at, &info);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_reuse_children_before(result, at, start, &before);
        }
        for (size_t i = before == 0; status == LITRYN_OK && !inside && i <= info.entry_count; ++i)
        {
            litryn_authored_entry inner = {0};
            status = i == 0 ? litryn_authored_result_child(result, at, before - 1, &inner.target)
                            : litryn_authored_result_entry(result, at, i - 1, &inner);
            if (status == LITRYN_OK)
            {
                status = litryn_reuse_query_bytes(result, inner.target, &body.start, &body.end);
            }
            inside = status == LITRYN_OK && body.start < start && start + length < body.end;
            body.holder = at;
            at = inside ? inner.target : at;
        }
        if (inside)
        {
            status = litryn_authored_result_node(result, at, &info);
        }
        litryn_authored_range between = {0};
        if (status == LITRYN_OK && inside && info.kind == LITRYN_AUTHORED_CONTENT &&
            litryn_reuse_query_between(result, at, &between) == LITRYN_OK &&
            start >= between.start && start - between.start <= between.count &&
            length <= between.count - (start - between.start))
        {
            body.content = at;
            status = litryn_vector_append(out, &body, 1);
        }
    }
    return status;
}

reuse_ref litryn_reuse_query_name(const reuse_view *view, const reuse_node *node)
{
    litryn_u32 local = LITRYN_AUTHORED_INDEX_NONE;
    if (node->payload_family == LITRYN_AUTHORED_PAYLOAD_CONSTRUCT)
    {
        local = node->payload.construct.name;
    }
    else if (node->payload_family == LITRYN_AUTHORED_PAYLOAD_BINDING ||
             node->payload_family == LITRYN_AUTHORED_PAYLOAD_NAMED)
    {
        local = node->payload.named.name;
    }
    return local == LITRYN_AUTHORED_INDEX_NONE ? REUSE_REF_NONE : make_ref(view->page->id, local);
}

const reuse_taken *litryn_reuse_query_taken(const litryn_vector *taken, litryn_u32 body,
                                            size_t *count)
{
    const reuse_taken *all = taken->data;
    size_t low = 0;
    size_t high = taken->length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        low = all[middle].body < body ? middle + 1 : low;
        high = all[middle].body < body ? high : middle;
    }
    *count = 0;
    while (low + *count < taken->length && all[low + *count].body == body)
    {
        ++*count;
    }
    return *count == 0 ? NULL : all + low;
}

/* The items of body `body` that `taken` leaves, in order, appended to `out` (reuse_rope_item). */
static litryn_result items_left(const litryn_authored_reuse_result *reuse, litryn_u32 body,
                                const litryn_vector *taken, litryn_vector *out)
{
    const reuse_rope *items = body_items(reuse, body);
    const size_t total = items == NULL ? 0 : items->item_count;
    size_t count;
    const reuse_taken *held = litryn_reuse_query_taken(taken, body, &count);
    litryn_result status = LITRYN_OK;
    size_t from = 0;
    for (size_t k = 0; status == LITRYN_OK && k <= count; ++k)
    {
        const size_t to = k < count ? held[k].first : total;
        reuse_rope_cursor cursor;
        reuse_rope_item item;
        status = litryn_reuse_sequence_cursor_init(items, from, &cursor);
        for (size_t i = from; status == LITRYN_OK && i < to; ++i)
        {
            status = litryn_reuse_sequence_cursor_next(&cursor, &item);
            status = status == LITRYN_OK ? litryn_vector_append(out, &item, 1) : status;
        }
        from = k < count ? to + held[k].count : to;
    }
    return status;
}

litryn_result litryn_reuse_query_push_inner(const litryn_authored_reuse_result *reuse,
                                            const reuse_view *view, const reuse_node *node,
                                            const litryn_vector *taken, litryn_vector *stack)
{
    const size_t mark = stack->length;
    const reuse_rope *items;
    litryn_result status = LITRYN_OK;
    if (in_body(reuse, node, &items))
    {
        litryn_vector left = {0};
        status = litryn_vector_init(&left, reuse->domain->allocator, sizeof(reuse_rope_item),
                                    alignof(reuse_rope_item));
        if (status == LITRYN_OK)
        {
            status = items_left(reuse, (litryn_u32)node->children.count, taken, &left);
        }
        for (size_t i = 0; status == LITRYN_OK && i < left.length; ++i)
        {
            status = litryn_vector_append(stack, &((const reuse_rope_item *)left.data)[i].child, 1);
        }
        litryn_vector_destroy(&left);
    }
    else if (node->children.count != 0)
    {
        status = litryn_vector_append(stack, page_children(view->page) + node->children.start,
                                      node->children.count);
    }
    for (size_t i = 0; status == LITRYN_OK && i < node->entries.count; ++i)
    {
        const reuse_ref target = page_entries(view->page)[node->entries.start + i].target;
        status = litryn_vector_append(stack, &target, 1);
    }
    for (size_t low = mark, high = stack->length; status == LITRYN_OK && low + 1 < high; ++low)
    {
        reuse_ref *refs = stack->data;
        const reuse_ref last = refs[--high];
        refs[high] = refs[low];
        refs[low] = last;
    }
    return status;
}

litryn_result litryn_reuse_query_collect_subtree(const litryn_authored_reuse_result *reuse,
                                                 reuse_ref root, const litryn_vector *taken,
                                                 litryn_vector *nodes, litryn_vector *names,
                                                 litryn_vector *bodies)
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
        const reuse_ref ref = ((const reuse_ref *)stack.data)[--stack.length];
        reuse_view *view;
        reuse_node *node;
        status = litryn_reuse_query_lookup_node_ref(reuse, ref, &view, &node);
        if (status != LITRYN_OK)
        {
            break;
        }
        const reuse_ref name = litryn_reuse_query_name(view, node);
        status = litryn_vector_append(nodes, &ref, 1);
        if (status == LITRYN_OK && name != REUSE_REF_NONE)
        {
            status = litryn_vector_append(names, &name, 1);
        }
        if (status == LITRYN_OK && node->children.start == REUSE_BODY_CHILDREN)
        {
            const litryn_u32 body = (litryn_u32)node->children.count;
            status = litryn_vector_append(bodies, &body, 1);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_push_inner(reuse, view, node, taken, &stack);
        }
    }
    litryn_vector_destroy(&stack);
    return status;
}
