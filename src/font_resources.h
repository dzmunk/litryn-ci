#ifndef LITRYN_FONT_RESOURCES_H
#define LITRYN_FONT_RESOURCES_H
#include "litryn/allocator.h"
#include "litryn/types.h"

/* Immutable byte-backed default instances. Namespace is caller-issued and never
 * reused for different bytes. Face IDs are dense, one-based entry IDs. Generic
 * callers attest UPEM/glyph count; the OpenType adapter checks them against bytes. */
typedef struct litryn_font_resource
{
    const unsigned char *bytes;
    size_t length;
    litryn_u32 face_index, units_per_em, glyph_count;
} litryn_font_resource;
typedef struct litryn_font_resources litryn_font_resources;

typedef struct litryn_font_resource_limits
{
    size_t faces, bytes, storage_bytes;
} litryn_font_resource_limits;

litryn_result litryn_font_resources_create(litryn_allocator, litryn_u64 identity,
                                           const litryn_font_resource *, size_t count,
                                           litryn_font_resource_limits, litryn_font_resources **);
litryn_result litryn_font_resources_retain(litryn_font_resources *);
void litryn_font_resources_destroy(litryn_font_resources *);
litryn_u64 litryn_font_resources_namespace(const litryn_font_resources *);
size_t litryn_font_resources_count(const litryn_font_resources *);
litryn_result litryn_font_resources_get(const litryn_font_resources *, litryn_u64 identity,
                                        litryn_u64 face_id, litryn_font_resource *);
#endif
