#include "font_resources.h"
#include <string.h>

struct litryn_font_resources
{
    litryn_allocator allocator;
    litryn_u64 identity;
    size_t references, count, length;
    litryn_font_resource *faces;
    unsigned char *bytes;
};

void litryn_font_resources_destroy(const litryn_font_resources *held)
{
    litryn_font_resources *r = (litryn_font_resources *)(void *)held;
    if (!r || --r->references)
    {
        return;
    }
    litryn_deallocate(r->allocator, r->bytes, r->length, 1);
    litryn_deallocate(r->allocator, r->faces, r->count * sizeof(*r->faces),
                      _Alignof(litryn_font_resource));
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_font_resources));
}

/* The first face before i given the same bytes (the same file, as a collection's faces are), else
 * i: its copy is kept once. */
static size_t earlier(const litryn_font_resource *faces, size_t i)
{
    for (size_t k = 0; k < i; ++k)
    {
        if (faces[k].bytes == faces[i].bytes && faces[k].length == faces[i].length)
        {
            return k;
        }
    }
    return i;
}

static litryn_u32 number_of(const litryn_font_resource *faces, size_t i)
{
    return faces[i].number ? faces[i].number : (litryn_u32)(i + 1);
}

/* Whether each face before i that has its number is the same one. */
static bool number_own(const litryn_font_resource *faces, size_t i)
{
    bool own = true;
    for (size_t k = 0; own && k < i; ++k)
    {
        own = number_of(faces, k) != number_of(faces, i) ||
              (faces[k].length == faces[i].length && faces[k].face_index == faces[i].face_index &&
               !memcmp(faces[k].bytes, faces[i].bytes, faces[i].length));
    }
    return own;
}

litryn_result litryn_font_resources_create(litryn_allocator a, litryn_u64 identity,
                                           const litryn_font_resource *faces, size_t count,
                                           litryn_font_resource_limits limits,
                                           litryn_font_resources **out)
{
    if (!out || !identity || !count || !faces || !limits.faces || !limits.bytes ||
        !limits.storage_bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > limits.faces || count > UINT32_MAX ||
        count > (SIZE_MAX - sizeof(litryn_font_resources)) / sizeof(*faces))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t storage = sizeof(litryn_font_resources) + count * sizeof(*faces);
    size_t bytes = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (!faces[i].bytes || !faces[i].length || !faces[i].units_per_em ||
            !faces[i].glyph_count || !number_own(faces, i))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (earlier(faces, i) < i)
        {
            continue;
        }
        if (faces[i].length > limits.bytes - bytes)
        {
            return LITRYN_ERROR_LIMIT;
        }
        bytes += faces[i].length;
    }
    if (storage > limits.storage_bytes || bytes > limits.storage_bytes - storage)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_font_resources *r = NULL;
    litryn_result s = litryn_allocate(a, sizeof(*r), _Alignof(litryn_font_resources), (void **)&r);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *r = (litryn_font_resources){
        .allocator = a, .identity = identity, .references = 1, .count = count, .length = bytes};
    s = litryn_allocate(a, count * sizeof(*faces), _Alignof(litryn_font_resource),
                        (void **)&r->faces);
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, bytes, 1, (void **)&r->bytes);
    }
    if (s != LITRYN_OK)
    {
        litryn_font_resources_destroy(r);
        return s;
    }
    size_t offset = 0;
    for (size_t i = 0; i < count; ++i)
    {
        r->faces[i] = faces[i];
        r->faces[i].number = number_of(faces, i);
        const size_t shared = earlier(faces, i);
        if (shared < i)
        {
            r->faces[i].bytes = r->faces[shared].bytes;
            continue;
        }
        memcpy(r->bytes + offset, faces[i].bytes, faces[i].length);
        r->faces[i].bytes = r->bytes + offset;
        offset += faces[i].length;
    }
    *out = r;
    return LITRYN_OK;
}

litryn_result litryn_font_resources_retain(const litryn_font_resources *r)
{
    if (!r)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r->references == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++((litryn_font_resources *)(void *)r)->references;
    return LITRYN_OK;
}

litryn_u64 litryn_font_resources_namespace(const litryn_font_resources *r)
{
    return r ? r->identity : 0;
}

size_t litryn_font_resources_count(const litryn_font_resources *r)
{
    return r ? r->count : 0;
}

litryn_result litryn_font_resources_get(const litryn_font_resources *r, litryn_u64 identity,
                                        litryn_u64 face, litryn_font_resource *out)
{
    const litryn_u64 id = litryn_font_face_id(face);
    if (!r || !out || r->identity != identity || !id || id > r->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->faces[(size_t)id - 1];
    return LITRYN_OK;
}

litryn_u64 litryn_font_resources_numbered(const litryn_font_resources *r, litryn_u64 face)
{
    const litryn_u64 id = litryn_font_face_id(face);
    return r && id && id <= r->count ? (face - id) | r->faces[(size_t)id - 1].number : 0;
}

litryn_u32 litryn_font_resources_find(const litryn_font_resources *r, litryn_u32 number)
{
    size_t i = 0;
    while (r && i < r->count && r->faces[i].number != number)
    {
        ++i;
    }
    return r && i < r->count ? (litryn_u32)(i + 1) : 0;
}
