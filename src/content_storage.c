#include "content_storage.h"

/* During construction all allocations draw from the same budget. Once the realization
 * lets go, only releases through the lasting allocator are possible. */
struct litryn_sealed_text
{
    litryn_content_storage *owner;
    litryn_allocator allocator;
    size_t references, bytes;
    litryn_text_itemization *items;
};

static void *reserve(litryn_content_storage *r, litryn_allocator allocator, size_t size,
                     size_t alignment)
{
    if (size > r->cap - r->live)
    {
        r->storage_limit = true;
        return NULL;
    }
    void *memory = NULL;
    if (litryn_allocate(allocator, size, alignment, &memory) != LITRYN_OK)
    {
        r->allocation_failed = true;
        return NULL;
    }
    ++r->allocations;
    r->live += size;
    if (r->live > r->peak)
    {
        r->peak = r->live;
    }
    return memory;
}

static void release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_content_storage *r = user;
    if (memory != NULL)
    {
        r->live -= size;
        litryn_deallocate(r->allocator, memory, size, alignment);
    }
}

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_content_storage *s = user;
    return reserve(s, s->allocator, size, alignment);
}

litryn_allocator litryn_content_storage_init(litryn_content_storage *s, litryn_allocator allocator,
                                             size_t initial, size_t cap)
{
    *s = (litryn_content_storage){
        .allocator = allocator, .live = initial, .peak = initial, .allocations = 1, .cap = cap};
    return (litryn_allocator){.user = s, .allocate = allocate, .deallocate = release};
}

static void *text_allocate(void *user, size_t size, size_t alignment)
{
    litryn_sealed_text *t = user;
    if (!t->owner)
    {
        return NULL;
    }
    void *p = reserve(t->owner, t->allocator, size, alignment);
    if (p)
    {
        t->bytes += size;
    }
    return p;
}

static void text_release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_sealed_text *t = user;
    if (memory)
    {
        if (t->owner)
        {
            t->owner->live -= size;
        }
        t->bytes -= size;
        litryn_deallocate(t->allocator, memory, size, alignment);
    }
}

litryn_result litryn_content_storage_text(litryn_content_storage *s, litryn_allocator lasting,
                                          litryn_allocator *out)
{
    if (s->text)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_sealed_text *t = reserve(s, lasting, sizeof(*t), _Alignof(litryn_sealed_text));
    if (!t)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    *t = (litryn_sealed_text){
        .owner = s, .allocator = lasting, .references = 1, .bytes = sizeof(*t)};
    s->text = t;
    *out = (litryn_allocator){.user = t, .allocate = text_allocate, .deallocate = text_release};
    return LITRYN_OK;
}

litryn_sealed_text *litryn_content_storage_hold(const litryn_content_storage *s, size_t *bytes)
{
    litryn_sealed_text *t = s->text;
    if (!t || !bytes || t->references == SIZE_MAX)
    {
        return NULL;
    }
    ++t->references;
    *bytes = t->bytes;
    return t;
}

void litryn_sealed_text_drop(litryn_sealed_text *t)
{
    if (t && --t->references == 0)
    {
        litryn_text_itemization_destroy(t->items);
        litryn_deallocate(t->allocator, t, sizeof(*t), _Alignof(litryn_sealed_text));
    }
}

void litryn_content_storage_finish(litryn_content_storage *s, litryn_text_itemization *items)
{
    if (s->text)
    {
        s->text->owner = NULL;
        s->text->items = items;
        litryn_sealed_text_drop(s->text);
    }
}
