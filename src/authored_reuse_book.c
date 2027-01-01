#include "authored_reuse_import.h"
#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include "authored_reuse_store.h"

#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/* The files of a book as one result (litryn_authored_reuse_book): the other files' nodes are taken
 * into the store of the edited file's result once, and at each edit a view of that states where
 * every file's root children stand. */

/* The other files of a result as they become `files`. */
typedef struct taking
{
    const litryn_authored_book_file *files; /* files[k + 1] is the book's files[k]. */
    const litryn_authored_reuse_result *old;
    litryn_authored_reuse_result *reuse; /* The result in the making. */
    reuse_book *book;                    /* Its files. */
    litryn_vector stays;                 /* bool: whether each of the old book's files does. */
    litryn_vector
        first; /* size_t: each file's first item in the import; SIZE_MAX for one it had. */
    reuse_import import;
    size_t items; /* Of the files read, in it: those of the bodies in them stand behind. */
    litryn_vector removed, names, bodies; /* reuse_ref, reuse_ref, litryn_u32: what goes. */
    litryn_vector added, added_names;     /* reuse_ref */
    litryn_authored_reuse_measurement measured;
} taking;

static size_t files_of(const litryn_authored_reuse_result *reuse)
{
    return reuse->book == NULL ? 0 : reuse->book->file_count;
}

/* Whether `had` is the file `now`: an id names bytes. */
static bool same_file(const reuse_book_file *had, const litryn_authored_book_file *now)
{
    litryn_authored_source_entry entry;
    return had->some == (now->children != NULL) &&
           litryn_authored_result_source(now->authored, 0, &entry) == LITRYN_OK &&
           litryn_source_id_equal(had->source.id, entry.id) &&
           had->source.revision == entry.revision && had->source.length == entry.length;
}

/* Whether `reuse` holds the other files of a book in their order, and the edited one's items only
 * where that one is in it. */
static bool carries(const litryn_authored_reuse_result *reuse,
                    const litryn_authored_book_file *files, size_t count)
{
    bool same = files_of(reuse) == count - 1 &&
                (files[0].parent != LITRYN_AUTHORED_BOOK_DETACHED || reuse->root_children == NULL);
    for (size_t k = 0; same && k + 1 < count; ++k)
    {
        same = same_file(&reuse->book->files[k], &files[k + 1]);
    }
    return same;
}

/* The nodes, names and bodies of a sequence's items, as what goes. */
static litryn_result take_away(taking *t, const reuse_rope *items)
{
    const litryn_vector none = {0};
    reuse_rope_cursor cursor;
    reuse_rope_item item;
    if (items == NULL)
    {
        return LITRYN_OK;
    }
    litryn_result status = litryn_reuse_sequence_cursor_init(items, 0, &cursor);
    while (status == LITRYN_OK && litryn_reuse_sequence_cursor_next(&cursor, &item) == LITRYN_OK)
    {
        status = litryn_reuse_query_collect_subtree(t->old, item.child, &none, &t->removed,
                                                    &t->names, &t->bodies);
    }
    return status;
}

/* Which of the files the result had stay, each found again by what it holds; the others are read
 * into the import. */
static litryn_result read_files(taking *t, size_t count)
{
    const size_t had = files_of(t->old);
    const bool gone = false;
    bool *stays;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < had; ++i)
    {
        status = litryn_vector_append(&t->stays, &gone, 1);
    }
    stays = t->stays.data;
    for (size_t k = 0; status == LITRYN_OK && k + 1 < count; ++k)
    {
        const litryn_authored_book_file *file = &t->files[k + 1];
        reuse_book_file *to = &t->book->files[k];
        size_t first = SIZE_MAX;
        size_t i = 0;
        while (i < had && (stays[i] || !same_file(&t->old->book->files[i], file)))
        {
            ++i;
        }
        if (i < had)
        {
            stays[i] = true;
            *to = t->old->book->files[i];
        }
        else
        {
            litryn_authored_handle content;
            litryn_authored_node_info info;
            litryn_u32 source;
            first = t->import.items.length;
            to->some = file->children != NULL;
            status = litryn_authored_result_source(file->authored, 0, &to->source);
            status = status == LITRYN_OK
                         ? litryn_authored_result_root_content(file->authored, &content)
                         : status;
            status = status == LITRYN_OK
                         ? litryn_authored_result_node(file->authored, content, &info)
                         : status;
            status = status == LITRYN_OK
                         ? litryn_reuse_import_source(
                               &t->import, (reuse_import_source){.result = file->authored}, &source)
                         : status;
            if (status == LITRYN_OK && file->children == NULL)
            {
                status =
                    litryn_reuse_import_lowered(&t->import, source, content, 0, info.child_count);
            }
            for (size_t c = 0;
                 status == LITRYN_OK && file->children != NULL && c < file->child_count; ++c)
            {
                status =
                    litryn_reuse_import_lowered(&t->import, source, content, file->children[c], 1);
            }
        }
        status = status == LITRYN_OK ? litryn_vector_append(&t->first, &first, 1) : status;
    }
    t->items = t->import.items.length;
    return status;
}

/* A file the import read as a body of its own, and the issues of its nodes. */
static litryn_result store_file(taking *t, size_t k, size_t first, size_t end)
{
    reuse_domain *domain = t->reuse->domain;
    reuse_book_file *file = &t->book->files[k];
    reuse_body *body = NULL;
    reuse_rope *rope = NULL;
    litryn_vector items;
    size_t from = 0;
    litryn_result status = litryn_vector_init(&items, domain->allocator, sizeof(reuse_rope_item),
                                              alignof(reuse_rope_item));
    for (size_t i = first; status == LITRYN_OK && i < end; ++i)
    {
        reuse_rope_item item;
        status = litryn_reuse_import_rope_item(&t->import, i, from, &item);
        if (status == LITRYN_OK)
        {
            item.order_key = (litryn_u64)(i - first + 1) * domain->order_stride;
            from += item.gap_before + item.extent;
            status = litryn_vector_append(&items, &item, 1);
        }
    }
    status =
        status == LITRYN_OK && from > file->source.length ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    status = status == LITRYN_OK
                 ? litryn_reuse_import_take_id(&domain->next_body_id, 1, &file->body)
                 : status;
    status = status == LITRYN_OK ? litryn_reuse_sequence_build(domain, items.data, items.length,
                                                               &rope, &t->measured)
                                 : status;
    status = status == LITRYN_OK
                 ? litryn_reuse_store_body_create(domain, rope, REUSE_REF_NONE, 0, 0, &body)
                 : status;
    if (status == LITRYN_OK)
    {
        body->entry = (litryn_u32)k + 1;
        status = litryn_reuse_store_body_add(t->reuse, file->body, body, &t->measured);
    }
    litryn_reuse_store_body_release(body);
    litryn_reuse_sequence_release(rope);
    litryn_vector_destroy(&items);
    file->first_page = t->import.first_page;
    file->page_count = t->import.pages.length;
    const size_t nodes = t->import.nodes.length;
    const size_t last = end < t->items ? import_item(&t->import, end)->node : nodes;
    for (size_t i = first < end ? import_item(&t->import, first)->node : last;
         status == LITRYN_OK && i < last; ++i)
    {
        reuse_page *page =
            ((reuse_page *const *)t->import.pages.data)[i / REUSE_PAGE_NODE_CAPACITY];
        file->issues += page_nodes(page)[i % REUSE_PAGE_NODE_CAPACITY].issues.count;
    }
    return status;
}

/* A file the result had, under the entry it has now. */
static litryn_result number_file(taking *t, size_t k)
{
    const litryn_u32 id = t->book->files[k].body;
    const reuse_body *had = body_get(t->reuse, id);
    reuse_body *body = NULL;
    if (had == NULL || had->entry == k + 1)
    {
        return had == NULL ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    litryn_result status = litryn_reuse_store_body_create(t->reuse->domain, had->items, had->holder,
                                                          had->group, had->start, &body);
    if (status == LITRYN_OK)
    {
        body->entry = (litryn_u32)k + 1;
        status = litryn_reuse_store_body_add(t->reuse, id, body, &t->measured);
    }
    litryn_reuse_store_body_release(body);
    return status;
}

/* The staged result with the files read, without those gone and, for a detached edited file,
 * without its items; then handles for what was made. */
static litryn_result store_files(taking *t, bool detached)
{
    const bool *stays = t->stays.data;
    const size_t *first = t->first.data;
    litryn_authored_reuse_result *reuse = t->reuse;
    litryn_result status = litryn_reuse_import_finish(&t->import, &t->measured);
    status =
        status == LITRYN_OK ? litryn_reuse_import_store(&t->import, reuse, &t->measured) : status;
    for (size_t i = 0; status == LITRYN_OK && i < files_of(t->old); ++i)
    {
        const litryn_u32 body = t->old->book->files[i].body;
        status = stays[i] ? LITRYN_OK : take_away(t, body_items(t->old, body));
        status =
            status == LITRYN_OK && !stays[i] ? litryn_vector_append(&t->bodies, &body, 1) : status;
    }
    if (status == LITRYN_OK && detached && reuse->root_children != NULL)
    {
        status = take_away(t, t->old->root_children);
        status = status == LITRYN_OK
                     ? litryn_reuse_store_splice(reuse, 0, 0, t->old->root_children->item_count,
                                                 NULL, 0, NULL, &t->measured)
                     : status;
    }
    for (size_t i = 0; status == LITRYN_OK && i < t->bodies.length; ++i)
    {
        status = litryn_reuse_store_body_drop(reuse, ((const litryn_u32 *)t->bodies.data)[i],
                                              &t->measured);
    }
    size_t end = t->items;
    for (size_t k = t->first.length; status == LITRYN_OK && k-- > 0;)
    {
        status = first[k] == SIZE_MAX ? number_file(t, k) : store_file(t, k, first[k], end);
        end = first[k] == SIZE_MAX ? end : first[k];
    }
    for (size_t i = 0; status == LITRYN_OK && i < t->import.nodes.length; ++i)
    {
        const reuse_ref ref = import_ref(&t->import, i);
        const reuse_ref name = import_name(&t->import, i);
        status = litryn_vector_append(&t->added, &ref, 1);
        status = status == LITRYN_OK && name != REUSE_REF_NONE
                     ? litryn_vector_append(&t->added_names, &name, 1)
                     : status;
    }
    status = status == LITRYN_OK
                 ? litryn_reuse_store_remap_names(reuse, t->names.data, t->names.length,
                                                  t->added_names.data, t->added_names.length, NULL,
                                                  0, &t->measured)
                 : status;
    return status == LITRYN_OK
               ? litryn_reuse_store_remap_nodes(reuse, t->removed.data, t->removed.length,
                                                t->added.data, t->added.length, NULL, 0,
                                                &t->measured)
               : status;
}

/* The handles of the document and its Content, which its page and a compaction give. */
static litryn_result state_root(litryn_authored_result *result, litryn_authored_reuse_result *reuse)
{
    litryn_result status =
        litryn_reuse_query_ref_to_public(reuse, reuse->content_ref, &reuse->content);
    status = status == LITRYN_OK
                 ? litryn_reuse_query_ref_to_public(reuse, reuse->root_ref, &reuse->root)
                 : status;
    result->root = reuse->root;
    return status;
}

/* `from` with these files for the others it had. */
static litryn_result take_files(const litryn_authored_result *from,
                                const litryn_authored_book_file *files, size_t count,
                                litryn_authored_result **out)
{
    reuse_domain *domain = from->reuse->domain;
    const litryn_allocator allocator = domain->allocator;
    litryn_authored_result *result = NULL;
    taking t = {.files = files, .old = from->reuse};
    litryn_result status = litryn_reuse_import_init(&t.import, domain, NULL);

    const struct
    {
        litryn_vector *list;
        size_t size, alignment;
    } lists[] = {{&t.stays, sizeof(bool), alignof(bool)},
                 {&t.first, sizeof(size_t), alignof(size_t)},
                 {&t.removed, sizeof(reuse_ref), alignof(reuse_ref)},
                 {&t.names, sizeof(reuse_ref), alignof(reuse_ref)},
                 {&t.bodies, sizeof(litryn_u32), alignof(litryn_u32)},
                 {&t.added, sizeof(reuse_ref), alignof(reuse_ref)},
                 {&t.added_names, sizeof(reuse_ref), alignof(reuse_ref)}};

    for (size_t i = 0; status == LITRYN_OK && i < sizeof(lists) / sizeof(lists[0]); ++i)
    {
        status = litryn_vector_init(lists[i].list, allocator, lists[i].size, lists[i].alignment);
    }
    status = status == LITRYN_OK ? litryn_reuse_store_clone(from, &result, &t.reuse) : status;
    status = status == LITRYN_OK ? litryn_reuse_store_book_create(domain, count - 1, 0, &t.book)
                                 : status;
    status = status == LITRYN_OK ? read_files(&t, count) : status;
    status = status == LITRYN_OK ? store_files(&t, files[0].parent == LITRYN_AUTHORED_BOOK_DETACHED)
                                 : status;
    if (status == LITRYN_OK)
    {
        litryn_reuse_store_book_release(t.reuse->book);
        t.reuse->book = count > 1 ? t.book : NULL;
        t.book = count > 1 ? NULL : t.book;
        status = state_root(result, t.reuse);
    }
    if (status == LITRYN_OK)
    {
        *out = result;
        result = NULL;
    }
    litryn_authored_result_destroy(result);
    litryn_reuse_store_book_release(t.book);
    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); ++i)
    {
        litryn_vector_destroy(lists[i].list);
    }
    litryn_reuse_import_destroy(&t.import);
    return status;
}

/* Where a file stands: at which root child of which other. */
typedef struct file_place
{
    litryn_u32 parent, entry;
    size_t at;
} file_place;

static int compare_places(const void *left, const void *right)
{
    const file_place *a = left;
    const file_place *b = right;
    const int parents = (a->parent > b->parent) - (a->parent < b->parent);
    return parents != 0 ? parents : (a->at > b->at) - (a->at < b->at);
}

/* The runs of a view as they are laid. */
typedef struct laying
{
    const litryn_authored_reuse_result *reuse;
    reuse_book *book;
    const file_place *places; /* The other files' and the edited one's, by parent and place. */
    size_t count;             /* Of the files that stand somewhere. */
    size_t laid;
    size_t room; /* For runs. */
} laying;

static litryn_result lay_run(laying *l, litryn_u32 body, size_t first, size_t count)
{
    reuse_book *book = l->book;
    if (book->run_count == l->room)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    book->runs[book->run_count++] =
        (reuse_run){.body = body, .first = first, .count = count, .at = book->children};
    book->children += count;
    return LITRYN_OK;
}

/* The root children of file `entry`, each file named by one after it; a tree of files is never
 * deeper than it has files. */
static litryn_result lay_file(laying *l, litryn_u32 entry, size_t depth)
{
    const litryn_u32 body = entry == 0 ? 0 : l->book->files[entry - 1].body;
    const reuse_rope *items = body_items(l->reuse, body);
    const size_t count = items == NULL ? 0 : items->item_count;
    size_t first = 0;
    size_t next = 0;
    size_t high = l->count;
    if (depth > l->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    ++l->laid;
    while (next < high)
    {
        const size_t middle = next + (high - next) / 2;
        next = l->places[middle].parent < entry ? middle + 1 : next;
        high = l->places[middle].parent < entry ? high : middle;
    }
    litryn_result status = LITRYN_OK;
    for (; status == LITRYN_OK && next < l->count && l->places[next].parent == entry; ++next)
    {
        const size_t at = l->places[next].at;
        const size_t past =
            items == NULL || at == SIZE_MAX ? 0 : litryn_reuse_sequence_count_before(items, at + 1);
        reuse_rope_item item;
        size_t before = 0;
        status = past <= first ? LITRYN_ERROR_INVALID_ARGUMENT
                               : litryn_reuse_sequence_get(items, past - 1, &item, &before);
        status = status == LITRYN_OK && before + item.gap_before != at
                     ? LITRYN_ERROR_INVALID_ARGUMENT
                     : status;
        status = status == LITRYN_OK ? lay_run(l, body, first, past - first) : status;
        status = status == LITRYN_OK ? lay_file(l, l->places[next].entry, depth + 1) : status;
        first = past;
    }
    return status == LITRYN_OK && (entry == 0 || first < count)
               ? lay_run(l, body, first, count - first)
               : status;
}

/* The runs of `book`, whose files are given. */
static litryn_result lay_book(const litryn_authored_reuse_result *reuse,
                              const litryn_authored_book_file *files, size_t count, size_t room,
                              reuse_book *book)
{
    file_place *places = NULL;
    size_t bytes;
    size_t main_entry = SIZE_MAX;
    laying l = {.reuse = reuse, .book = book, .room = room};
    if (count >= UINT32_MAX || !multiply_size(count, sizeof(*places), &bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_result status =
        litryn_allocate(reuse->domain->allocator, bytes, alignof(file_place), (void **)&places);
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        if (files[i].parent == LITRYN_AUTHORED_BOOK_MAIN)
        {
            status = main_entry == SIZE_MAX ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
            main_entry = i;
        }
        else if (files[i].parent != LITRYN_AUTHORED_BOOK_DETACHED)
        {
            places[l.count++] =
                (file_place){.parent = files[i].parent, .entry = (litryn_u32)i, .at = files[i].at};
        }
    }
    status = status == LITRYN_OK && main_entry == SIZE_MAX ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    if (status == LITRYN_OK)
    {
        qsort(places, l.count, sizeof(*places), compare_places);
        l.places = places;
        book->main_entry = (litryn_u32)main_entry;
        book->detached = files[0].parent == LITRYN_AUTHORED_BOOK_DETACHED;
        status = lay_file(&l, book->main_entry, 0);
    }
    /* Each file in its place, once. */
    status = status == LITRYN_OK && l.laid != l.count + 1 ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    litryn_deallocate(reuse->domain->allocator, places, bytes, alignof(file_place));
    return status;
}

/* The book `from` carries, as a result of its own over the bytes the edited file has now. */
static litryn_result view_files(const litryn_authored_result *from,
                                const litryn_authored_book_file *files, size_t count,
                                litryn_authored_result **out)
{
    reuse_domain *domain = from->reuse->domain;
    const reuse_book *had = from->reuse->book;
    const size_t room = 2 * count;
    litryn_authored_reuse_measurement measured = {0};
    litryn_authored_result *result = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    reuse_book *book = NULL;
    reuse_page *page = NULL;
    reuse_import import = {0};
    litryn_result status = litryn_reuse_store_clone(from, &result, &reuse);
    status = status == LITRYN_OK ? litryn_reuse_store_book_create(domain, count - 1, room, &book)
                                 : status;
    for (size_t k = 0; status == LITRYN_OK && k + 1 < count; ++k)
    {
        book->files[k] = had->files[k];
        book->files[k].text = files[k + 1].source;
    }
    status = status == LITRYN_OK ? lay_book(reuse, files, count, room, book) : status;
    status = status == LITRYN_OK
                 ? litryn_authored_result_source(files[0].authored, 0, &reuse->source)
                 : status;
    if (status != LITRYN_OK)
    {
        litryn_reuse_store_book_release(book);
        litryn_authored_result_destroy(result);
        return status;
    }
    litryn_reuse_store_book_release(reuse->book);
    reuse->book = book;
    reuse->tail_gap = reuse->root_children == NULL
                          ? reuse->source.length
                          : reuse->source.length - reuse->root_children->source_width;
    const reuse_ref was[2] = {reuse->content_ref, reuse->root_ref};
    reuse_view *view;
    reuse_node *node;
    status = litryn_reuse_import_init(&import, domain, NULL);
    status = status == LITRYN_OK ? litryn_reuse_query_lookup_node_ref(reuse, was[1], &view, &node)
                                 : status;
    if (status == LITRYN_OK)
    {
        /* The edited file's issues, without its document's, and the others'. */
        reuse->issue_count =
            reuse->root_children == NULL ? 0 : from->reuse->issue_count - node->issues.count;
        for (size_t k = 0; k < book->file_count; ++k)
        {
            reuse->issue_count += book->files[k].issues;
        }
        status = litryn_reuse_import_create_header_page(&import, reuse, &page, &reuse->content_ref,
                                                        &reuse->root_ref, &measured);
    }
    if (status == LITRYN_OK)
    {
        reuse->issue_count += page_nodes(page)[ref_slot(reuse->root_ref)].issues.count;
        status = litryn_reuse_store_catalog_add_page(reuse, page, &measured);
        litryn_reuse_store_page_release(page);
    }
    if (status == LITRYN_OK)
    {
        const reuse_ref made[2] = {reuse->content_ref, reuse->root_ref};
        const reuse_handle_pair pairs[2] = {{.made = made[0], .handle = reuse->content.index},
                                            {.made = made[1], .handle = reuse->root.index}};
        status = litryn_reuse_store_remap_nodes(reuse, was, 2, made, 2, pairs, 2, &measured);
    }
    status = status == LITRYN_OK ? state_root(result, reuse) : status;
    if (status == LITRYN_OK)
    {
        *out = result;
        result = NULL;
    }
    litryn_authored_result_destroy(result);
    litryn_reuse_import_destroy(&import);
    return status;
}

litryn_result litryn_authored_reuse_book(const litryn_authored_book_file *files, size_t count,
                                         const litryn_authored_result *last,
                                         litryn_authored_result **out_own,
                                         litryn_authored_result **out_view)
{
    if (files == NULL || count == 0 || out_own == NULL || out_view == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (files[i].authored == NULL || files[i].source == NULL ||
            (i != 0 && files[i].parent == LITRYN_AUTHORED_BOOK_DETACHED))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const bool detached = files[0].parent == LITRYN_AUTHORED_BOOK_DETACHED;
    const litryn_authored_result *from = files[0].authored;
    litryn_authored_result *stored = NULL; /* The edited file's lowering, once stored. */
    litryn_authored_result *own = NULL;
    litryn_result status = LITRYN_OK;
    if (count == 1 && (from->reuse == NULL || from->reuse->book == NULL))
    {
        return files[0].parent == LITRYN_AUTHORED_BOOK_MAIN ? LITRYN_OK
                                                            : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (detached && last != NULL && last->reuse != NULL && last->reuse->root_children == NULL)
    {
        from = last;
    }
    else if (from->reuse == NULL)
    {
        status = litryn_authored_reuse_initialize(from, &stored, NULL);
        from = stored;
    }
    if (status == LITRYN_OK && !carries(from->reuse, files, count))
    {
        status = take_files(from, files, count, &own);
        from = own;
    }
    status = status == LITRYN_OK && count > 1 ? view_files(from, files, count, out_view) : status;
    if (status == LITRYN_OK && !detached)
    {
        *out_own = own != NULL ? own : stored;
        own = own != NULL ? NULL : own;
        stored = *out_own == stored ? NULL : stored;
    }
    litryn_authored_result_destroy(own);
    litryn_authored_result_destroy(stored);
    return status;
}
