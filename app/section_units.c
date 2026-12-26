#include "section_units.h"
#include <string.h>

/* A unit without its bytes. Its comparison values follow its header. */
static litryn_result create(litryn_allocator a, size_t length, const void *key, size_t size,
                            litryn_section_unit **out)
{
    if (size > SIZE_MAX - sizeof(litryn_section_unit))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (size && !key)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_section_unit *u = NULL;
    const litryn_result status =
        litryn_allocate(a, sizeof(*u) + size, _Alignof(litryn_section_unit), (void **)&u);
    if (status == LITRYN_OK)
    {
        *u = (litryn_section_unit){
            .allocator = a, .references = 1, .length = length, .key_length = size};
        if (size)
        {
            memcpy(u->key, key, size);
        }
        *out = u;
    }
    return status;
}

litryn_result litryn_section_unit_create_keyed(litryn_allocator a, const unsigned char *bytes,
                                               size_t length, const void *key, size_t size,
                                               litryn_section_unit **out)
{
    litryn_section_unit *u = NULL;
    litryn_result status = create(a, length, key, size, &u);
    void *storage = NULL;
    if (status == LITRYN_OK && bytes && length)
    {
        status = litryn_allocate(a, length, 1, &storage);
    }
    if (status != LITRYN_OK)
    {
        litryn_section_unit_drop(u);
        return status;
    }
    if (storage)
    {
        memcpy(storage, bytes, length);
        u->bytes = storage;
    }
    *out = u;
    return LITRYN_OK;
}

litryn_result litryn_section_unit_create(litryn_allocator a, const unsigned char *bytes,
                                         size_t length, litryn_section_unit **out)
{
    return litryn_section_unit_create_keyed(a, bytes, length, NULL, 0, out);
}

void litryn_section_unit_hold(litryn_section_unit *u)
{
    ++u->references;
}

void litryn_section_unit_drop(litryn_section_unit *u)
{
    if (u && !--u->references)
    {
        litryn_deallocate(u->allocator, (void *)(uintptr_t)u->bytes, u->bytes ? u->length : 0, 1);
        litryn_deallocate(u->allocator, u, sizeof(*u) + u->key_length,
                          _Alignof(litryn_section_unit));
    }
}

static litryn_u64 segment_hash(const litryn_section_entry *entries, size_t count,
                               const unsigned char *bytes)
{
    litryn_u64 h = 0;
    for (size_t k = 0; k < count; ++k)
    {
        h = litryn_section_entry_hash(h, &entries[k], bytes);
    }
    return litryn_section_hash_mix(h, count);
}

litryn_result litryn_section_segment_create(litryn_allocator a, const litryn_section_entry *entries,
                                            size_t count, const unsigned char *bytes, size_t own,
                                            litryn_section_segment **out)
{
    if (count > (SIZE_MAX - sizeof(litryn_section_segment)) / sizeof(litryn_section_entry) ||
        own > SIZE_MAX - sizeof(litryn_section_segment) - count * sizeof(litryn_section_entry))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t length = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_section_entry *e = &entries[k];
        const size_t room = e->unit ? e->unit->length : own;
        if (e->offset > room || e->length > room - e->offset || e->length > SIZE_MAX - length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        length += e->length;
    }
    const size_t size = sizeof(litryn_section_segment) + count * sizeof(litryn_section_entry) + own;
    litryn_section_segment *s = NULL;
    const litryn_result made =
        litryn_allocate(a, size, _Alignof(litryn_section_segment), (void **)&s);
    if (made != LITRYN_OK)
    {
        return made;
    }
    *s = (litryn_section_segment){.allocator = a,
                                  .references = 1,
                                  .count = count,
                                  .length = length,
                                  .own = own,
                                  .hash = segment_hash(entries, count, bytes)};
    if (count)
    {
        memcpy(s->entries, entries, count * sizeof(*entries));
    }
    if (own)
    {
        memcpy(s->entries + count, bytes, own);
    }
    for (size_t k = 0; k < count; ++k)
    {
        if (entries[k].unit)
        {
            litryn_section_unit_hold(entries[k].unit);
        }
    }
    *out = s;
    return LITRYN_OK;
}

void litryn_section_segment_hold(litryn_section_segment *s)
{
    ++s->references;
}

void litryn_section_segment_drop(litryn_section_segment *s)
{
    if (!s || --s->references)
    {
        return;
    }
    for (size_t k = 0; k < s->count; ++k)
    {
        litryn_section_unit_drop(s->entries[k].unit);
    }
    litryn_deallocate(s->allocator, s,
                      sizeof(litryn_section_segment) + s->count * sizeof(litryn_section_entry) +
                          s->own,
                      _Alignof(litryn_section_segment));
}

bool litryn_section_segment_same(const litryn_section_segment *a, const litryn_section_segment *b)
{
    bool same = a->length == b->length && a->count == b->count;
    for (size_t k = 0; same && a != b && k < a->count; ++k)
    {
        const litryn_section_entry *x = &a->entries[k];
        const litryn_section_entry *y = &b->entries[k];
        const unsigned char *of = litryn_section_entry_bytes(a, k);
        const unsigned char *is = litryn_section_entry_bytes(b, k);
        same = x->length == y->length && x->kind == y->kind &&
               (!x->length || (x->unit && x->unit == y->unit && x->offset == y->offset) ||
                (of && is && !memcmp(of, is, x->length)));
    }
    return same;
}
