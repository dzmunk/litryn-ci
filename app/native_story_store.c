/* Retained story results and the checkpoints shared by publication and speculative layout. */
#include "native_publication_internal.h"
#include <string.h>

litryn_result litryn_story_store_create(litryn_allocator a, size_t retained_limit,
                                        litryn_story_store **out)
{
    if (!litryn_allocator_is_valid(a) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_story_store *store = NULL;
    TRY(litryn_allocate(a, sizeof(*store), _Alignof(litryn_story_store), (void **)&store));
    memset(store, 0, sizeof(*store));
    store->allocator = a;
    store->limit = retained_limit;
    litryn_result r = litryn_vector_init(&store->shared, a, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&store->pages, a, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&store->entries, a, sizeof(story_entry), _Alignof(story_entry));
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&store->shared);
        litryn_vector_destroy(&store->pages);
        litryn_deallocate(a, store, sizeof(*store), _Alignof(litryn_story_store));
        return r;
    }
    *out = store;
    return LITRYN_OK;
}

void litryn_story_store_destroy(litryn_story_store *store)
{
    if (store)
    {
        const litryn_allocator a = store->allocator;
        litryn_story_store_clear(store);
        litryn_vector_destroy(&store->shared);
        litryn_vector_destroy(&store->pages);
        litryn_vector_destroy(&store->entries);
        litryn_deallocate(a, store, sizeof(*store), _Alignof(litryn_story_store));
    }
}

struct litryn_story_store_mark
{
    litryn_vector shared, pages, entries; /* entries hold a reference on each result. */
};

static void mark_entries_release(litryn_vector *entries)
{
    const story_entry *e = entries->data;
    for (size_t i = 0; i < entries->length; ++i)
    {
        litryn_story_result_release(e[i].result);
    }
    litryn_vector_destroy(entries);
}

litryn_result litryn_story_store_mark_create(litryn_story_store *store,
                                             litryn_story_store_mark **out)
{
    if (!store || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_allocator a = store->allocator;
    litryn_story_store_mark *m = NULL;
    TRY(litryn_allocate(a, sizeof(*m), _Alignof(litryn_story_store_mark), (void **)&m));
    memset(m, 0, sizeof(*m));
    litryn_result r = litryn_native_publication_vector_copy(&m->shared, &store->shared, a);
    if (r == LITRYN_OK)
    {
        r = litryn_native_publication_vector_copy(&m->pages, &store->pages, a);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&m->entries, a, sizeof(story_entry), _Alignof(story_entry));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&m->entries, store->entries.length);
    }
    const story_entry *e = store->entries.data;
    for (size_t i = 0; r == LITRYN_OK && i < store->entries.length; ++i)
    {
        if (e[i].result)
        {
            ++e[i].result->references;
            /* A continuation is not marked: the store put back has none. */
            story_entry copy = e[i];
            copy.continued = NULL;
            copy.continued_bytes = 0;
            copy.held = false;
            (void)litryn_vector_append(&m->entries, &copy, 1); /* Reserved. */
        }
    }
    if (r != LITRYN_OK)
    {
        mark_entries_release(&m->entries);
        litryn_vector_destroy(&m->shared);
        litryn_vector_destroy(&m->pages);
        litryn_deallocate(a, m, sizeof(*m), _Alignof(litryn_story_store_mark));
        return r;
    }
    *out = m;
    return LITRYN_OK;
}

litryn_result litryn_story_store_restore(litryn_story_store *store,
                                         const litryn_story_store_mark *m)
{
    if (!store || !m)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Capturing can clear, replace or grow these vectors, never shrink them.
     * Restoring a checkpoint in its own store needs no new memory. */
    TRY(litryn_vector_reserve(&store->shared, m->shared.length));
    TRY(litryn_vector_reserve(&store->pages, m->pages.length));
    TRY(litryn_vector_reserve(&store->entries, m->entries.length));
    litryn_story_store_clear(store);
    store->shared.length = store->pages.length = 0;
    (void)litryn_vector_append(&store->shared, m->shared.data, m->shared.length);
    (void)litryn_vector_append(&store->pages, m->pages.data, m->pages.length);
    const story_entry *e = m->entries.data;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        ++e[i].result->references;
        (void)litryn_vector_append(&store->entries, &e[i], 1);
    }
    /* Counted as they are now: a continuation ended since frees bytes its result was counted
     * with when marked. */
    store->retained_bytes = 0;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        store->retained_bytes += e[i].result->bytes;
    }
    return LITRYN_OK;
}

void litryn_story_store_mark_release(litryn_story_store *store, litryn_story_store_mark *m)
{
    if (store && m)
    {
        mark_entries_release(&m->entries);
        litryn_vector_destroy(&m->shared);
        litryn_vector_destroy(&m->pages);
        litryn_deallocate(store->allocator, m, sizeof(*m), _Alignof(litryn_story_store_mark));
    }
}
