#include "section_units.h"
#include <string.h>

/* A snapshot's comparison values follow its immutable header. Releasing
 * the wire bytes cannot release those values or expose them as output. */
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
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_section_unit_restore(u, bytes, length);
    if (status == LITRYN_OK)
    {
        *out = u;
    }
    else
    {
        litryn_section_unit_drop(u);
    }
    return status;
}

litryn_result litryn_section_unit_create(litryn_allocator a, const unsigned char *bytes,
                                         size_t length, litryn_section_unit **out)
{
    return litryn_section_unit_create_keyed(a, bytes, length, NULL, 0, out);
}

litryn_result litryn_section_unit_create_released(litryn_allocator a, size_t length,
                                                  litryn_section_unit **out)
{
    return create(a, length, NULL, 0, out);
}

litryn_result litryn_section_unit_restore(litryn_section_unit *u, const unsigned char *bytes,
                                          size_t length)
{
    if (u->bytes || length != u->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!length) /* None is no storage: an empty unit's bytes are a place holding none. */
    {
        static const unsigned char none[1];
        u->bytes = (unsigned char *)none;
        return LITRYN_OK;
    }
    void *storage = NULL;
    const litryn_result made = litryn_allocate(u->allocator, length, 1, &storage);
    if (made == LITRYN_OK)
    {
        memcpy(storage, bytes, length);
        u->bytes = storage;
    }
    return made;
}

void litryn_section_unit_release(litryn_section_unit *u)
{
    if (u && u->bytes && u->length)
    {
        litryn_deallocate(u->allocator, u->bytes, u->length, 1);
        u->bytes = NULL;
    }
}

void litryn_section_unit_hold(litryn_section_unit *u)
{
    ++u->references;
}

void litryn_section_unit_drop(litryn_section_unit *u)
{
    if (u && !--u->references)
    {
        litryn_section_unit_release(u);
        litryn_deallocate(u->allocator, u, sizeof(*u) + u->key_length,
                          _Alignof(litryn_section_unit));
    }
}

litryn_u64 litryn_section_segment_hash(const litryn_section_entry *entries, size_t count,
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
                                  .hash = litryn_section_segment_hash(entries, count, bytes)};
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
