#ifndef LITRYN_SECTION_UNITS_H
#define LITRYN_SECTION_UNITS_H
#include "litryn/types.h"
#include "litryn/vector.h"

#include <stdint.h>
#include <string.h>

/* Bytes of a publication kept for later ones: a page's paint, a story's snapshot chunk, a source's.
 * Immutable once made and reference counted. Its allocator outlives every holder (a story store's,
 * or the publication's caller's). A page's packet units have none, `bytes` NULL: the unit is their
 * identity and length, and a publication that refers to them makes them from the records it holds
 * where a reader asks (litryn_native_publication_entry_bytes). */
typedef struct litryn_section_unit
{
    litryn_allocator allocator;
    size_t references, length;
    const unsigned char *bytes;
    size_t key_length;
    unsigned char key[]; /* Private exact comparison bytes, never wire bytes. */
} litryn_section_unit;

static inline const unsigned char *litryn_section_unit_bytes(const litryn_section_unit *u)
{
    return u->bytes;
}

/* A unit with one reference, of `length` bytes copied, or with `bytes` NULL without them. */
litryn_result litryn_section_unit_create(litryn_allocator, const unsigned char *bytes,
                                         size_t length, litryn_section_unit **);
litryn_result litryn_section_unit_create_keyed(litryn_allocator, const unsigned char *bytes,
                                               size_t length, const void *key, size_t size,
                                               litryn_section_unit **);
void litryn_section_unit_hold(litryn_section_unit *);
/* Drops a reference; the last frees the unit. NULL is ignored. */
void litryn_section_unit_drop(litryn_section_unit *);

/* A sections reply (PUBLISHING "Update transport"): its header's bytes, the magic then the
 * big-endian lengths of body, snapshot, packet, complete output and directory; and a directory
 * entry's, its kind in byte 7 and its big-endian length in bytes 8 to 15. */
#define LITRYN_SECTIONS_HEADER 48u
#define LITRYN_SECTIONS_ENTRY 16u

static inline void litryn_section_directory_entry(unsigned char out[LITRYN_SECTIONS_ENTRY],
                                                  unsigned kind, size_t length)
{
    memset(out, 0, LITRYN_SECTIONS_ENTRY);
    out[7] = (unsigned char)kind;
    litryn_u64 value = length;
    for (size_t j = LITRYN_SECTIONS_ENTRY; j > 8; --j)
    {
        out[j - 1] = (unsigned char)(value & 255u);
        value >>= 8;
    }
}

/* One directory entry of a segment (PUBLISHING "Update transport"): its kind and length, and
 * the bytes it stands for, `length` bytes from `offset` of `unit` (held by the segment), or with
 * no unit from `offset` of the segment's own bytes. */
typedef struct litryn_section_entry
{
    litryn_section_unit *unit;
    size_t offset, length;
    unsigned kind;
} litryn_section_entry;

/* The piece kind of a run of snapshot units taken as one of the last sections' segments
 * (litryn_section_piece.kind). */
#define LITRYN_SECTION_RUN_PIECE 7u
/* The piece kind of a list of segments, which the sections take as they are. */
#define LITRYN_SECTION_LIST_PIECE 8u

/* Consecutive directory entries of sections, with what they stand for: a publication's sections
 * are a list of segments, in order, and a stretch equal to one of the last publication's (the
 * same entries standing for the same bytes of the same units, its own bytes the same) is that
 * very segment, so a reader holding the last list knows it unread. Immutable once made and
 * reference counted; `hash` is its content's, equal for equal segments. Its own bytes follow its
 * entries (litryn_section_segment_bytes). */
typedef struct litryn_section_segment
{
    litryn_allocator allocator;
    size_t references, count, length, own;
    litryn_u64 hash;
    litryn_section_entry entries[];
} litryn_section_segment;

static inline const unsigned char *litryn_section_segment_bytes(const litryn_section_segment *s)
{
    return (const unsigned char *)(s->entries + s->count);
}

/* Segments that stand in the sections one after another, `length` bytes together: a publication's
 * pages, or its packet. Borrowed of what made them. */
typedef struct litryn_section_list
{
    litryn_section_segment *const *segments;
    size_t count, length;
} litryn_section_list;

/* The segments a vector holds (litryn_section_segment *), `length` bytes together. */
static inline litryn_section_list litryn_section_list_of(const litryn_vector *segments,
                                                         size_t length)
{
    return (litryn_section_list){segments->data, segments->length, length};
}

/* The bytes entry k of a segment stands for, NULL where its unit has none. */
static inline const unsigned char *litryn_section_entry_bytes(const litryn_section_segment *s,
                                                              size_t k)
{
    const litryn_section_entry *e = &s->entries[k];
    if (!e->unit)
    {
        return litryn_section_segment_bytes(s) + e->offset;
    }
    const unsigned char *bytes = litryn_section_unit_bytes(e->unit);
    return bytes ? bytes + e->offset : NULL;
}

/* A segment of `count` entries, each unit held, with `own` bytes of its own copied from `bytes`
 * (the entries without a unit index them), and one reference. Every entry must lie within its unit
 * or the own bytes. */
litryn_result litryn_section_segment_create(litryn_allocator, const litryn_section_entry *entries,
                                            size_t count, const unsigned char *bytes, size_t own,
                                            litryn_section_segment **);
void litryn_section_segment_hold(litryn_section_segment *);
/* Drops a reference; the last drops its units' and frees it. NULL is ignored. */
void litryn_section_segment_drop(litryn_section_segment *);
/* Whether two stand for the same bytes, in entries of the same kinds and lengths: those without
 * bytes for the same ones of a unit. */
bool litryn_section_segment_same(const litryn_section_segment *, const litryn_section_segment *);

/* A segment's hash is each entry's folded in order (litryn_section_entry_hash, from 0), then the
 * count. */
static inline litryn_u64 litryn_section_hash_mix(litryn_u64 h, litryn_u64 v)
{
    h ^= v + 0x9E3779B97F4A7C15u + (h << 6) + (h >> 2);
    return h * 0xFF51AFD7ED558CCDu;
}

/* h with `length` bytes folded in. */
static inline litryn_u64 litryn_section_bytes_hash(litryn_u64 h, const unsigned char *at,
                                                   size_t length)
{
    size_t i = 0;
    for (; i + 8 <= length; i += 8)
    {
        litryn_u64 v;
        memcpy(&v, at + i, 8);
        h = litryn_section_hash_mix(h, v);
    }
    litryn_u64 v = 0;
    if (i < length)
    {
        memcpy(&v, at + i, length - i);
    }
    return litryn_section_hash_mix(h, v);
}

/* h with one entry folded in: its kind and length, then its unit and offset, or its own bytes
 * (from `bytes`). */
static inline litryn_u64 litryn_section_entry_hash(litryn_u64 h, const litryn_section_entry *e,
                                                   const unsigned char *bytes)
{
    h = litryn_section_hash_mix(h, (litryn_u64)e->kind << 56 ^ e->length);
    if (e->unit)
    {
        return litryn_section_hash_mix(h, (litryn_u64)(uintptr_t)e->unit ^
                                              (litryn_u64)e->offset * 0xC2B2AE3D27D4EB4Fu);
    }
    return litryn_section_bytes_hash(h, bytes + e->offset, e->length);
}

#endif
