#ifndef LITRYN_FONT_RESOURCES_H
#define LITRYN_FONT_RESOURCES_H
#include "litryn/allocator.h"
#include "litryn/types.h"

/* Immutable byte-backed faces, static or variable. Namespace is caller-issued and never
 * reused for different bytes. Face IDs are dense, one-based entry IDs. Generic
 * callers attest UPEM/glyph count; the OpenType adapter checks them against bytes. */
typedef struct litryn_font_resource
{
    const unsigned char *bytes;
    size_t length;
    litryn_u32 face_index, units_per_em, glyph_count;
    /* What it is called in all the resources whose glyphs one document shows (OUTPUT "Outline
     * backend"): two faces of one number have the same bytes and index. Zero given is its ID. */
    litryn_u32 number;
} litryn_font_resource;
typedef struct litryn_font_resources litryn_font_resources;

/* A face value (litryn_typesetting_face.value) names a resource and, for a variable face, one
 * instance of it: the resource's one-based ID in the low 32 bits, and above them the instance
 * code, zero for a static face and for the regular instance (400, 100%) of a variable one; else the
 * weight (bits 0 to 9, zero for 400) and width (bits 10 to 23, thousandths, zero for 100%) of the
 * axes the face has. Bits 56 and up are the face's role in its text (typesetting.h), which names
 * neither the resource nor the instance. The value is a function of the face, its coordinates and
 * that role alone, so the same text in the same faces names the same values on every route,
 * whatever was asked before. */
static inline litryn_u64 litryn_font_face_id(litryn_u64 value)
{
    return value & UINT32_MAX;
}

static inline litryn_u32 litryn_font_face_instance(litryn_u64 value)
{
    return (litryn_u32)(value >> 32) & 0xffffffu;
}

/* The value without its role in its text: what names its outlines. */
static inline litryn_u64 litryn_font_face_outlines(litryn_u64 value)
{
    return value & ((UINT64_C(1) << 56) - 1);
}

static inline litryn_u64 litryn_font_face_value(litryn_u64 id, unsigned weight, unsigned width)
{
    return id | (litryn_u64)(weight | width << 10) << 32;
}

typedef struct litryn_font_resource_limits
{
    size_t faces, bytes, storage_bytes;
} litryn_font_resource_limits;

litryn_result litryn_font_resources_create(litryn_allocator, litryn_u64 identity,
                                           const litryn_font_resource *, size_t count,
                                           litryn_font_resource_limits, litryn_font_resources **);
litryn_result litryn_font_resources_retain(const litryn_font_resources *);
void litryn_font_resources_destroy(const litryn_font_resources *);
litryn_u64 litryn_font_resources_namespace(const litryn_font_resources *);
size_t litryn_font_resources_count(const litryn_font_resources *);
/* The resource of a face value (its ID; an instance shares its face's bytes). */
litryn_result litryn_font_resources_get(const litryn_font_resources *, litryn_u64 identity,
                                        litryn_u64 face, litryn_font_resource *);
/* A face value with its resource's number for its ID; zero for one of none of these. */
litryn_u64 litryn_font_resources_numbered(const litryn_font_resources *, litryn_u64 face);
/* The ID of the first resource of this number, zero for none. */
litryn_u32 litryn_font_resources_find(const litryn_font_resources *, litryn_u32 number);
#endif
