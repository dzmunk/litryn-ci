#ifndef LITRYN_SECTION_UNITS_H
#define LITRYN_SECTION_UNITS_H
#include "litryn/types.h"
#include "litryn/vector.h"

#include <stdint.h>
#include <string.h>

/* Bytes of a publication kept for later ones: a page's paint with its key, a packet unit, a story's
 * snapshot chunk. Immutable once made and reference counted. Its allocator outlives every holder
 * (a story store's, or the publication's caller's). A unit whose bytes its publication can make
 * again from records it holds may let them go between uses (litryn_section_unit_release): then
 * `bytes` is NULL, and its length and identity stay, until they are given back exactly. */
typedef struct litryn_section_unit
{
    litryn_allocator allocator;
    size_t references, length;
    unsigned char *bytes;
    size_t key_length;
    unsigned char key[]; /* Private exact comparison bytes, never wire bytes. */
} litryn_section_unit;

static inline const unsigned char *litryn_section_unit_bytes(const litryn_section_unit *u)
{
    return u->bytes;
}

litryn_result litryn_section_unit_create_keyed(litryn_allocator, const unsigned char *bytes,
                                               size_t length, const void *key, size_t size,
                                               litryn_section_unit **);
/* A unit holding a copy of length bytes, with one reference. */
litryn_result litryn_section_unit_create(litryn_allocator, const unsigned char *bytes,
                                         size_t length, litryn_section_unit **);
/* A unit of `length` bytes not yet held: released from the start (litryn_section_unit_restore). */
litryn_result litryn_section_unit_create_released(litryn_allocator, size_t length,
                                                  litryn_section_unit **);
void litryn_section_unit_hold(litryn_section_unit *);
/* Lets a unit's bytes go; its length stays. */
void litryn_section_unit_release(litryn_section_unit *);
/* Gives a released unit its bytes again: `length` bytes equal to its length, copied. */
litryn_result litryn_section_unit_restore(litryn_section_unit *, const unsigned char *bytes,
                                          size_t length);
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

/* A page's stretch of directory entries in one section (body or packet): its first entry's index
 * and logical offset, and its entries and their bytes. A held group's stretch is the last
 * publication's same group, written neither in bytes nor in entries (entries is 0). */
typedef struct litryn_section_group
{
    size_t entry, at, entries, length;
    bool held;
} litryn_section_group;

/* The piece kind of a held group (litryn_section_piece.kind). */
#define LITRYN_SECTION_GROUP_PIECE 6u
/* The piece kind of a run of snapshot units taken as one of the last sections' segments. */
#define LITRYN_SECTION_RUN_PIECE 7u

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

/* The bytes entry k of a segment stands for, NULL while its unit's are released. */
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
/* The hash litryn_section_segment_create gives a segment of these entries and own bytes: each
 * entry's folded in order (litryn_section_entry_hash, from 0), then the count. */
litryn_u64 litryn_section_segment_hash(const litryn_section_entry *entries, size_t count,
                                       const unsigned char *bytes);

static inline litryn_u64 litryn_section_hash_mix(litryn_u64 h, litryn_u64 v)
{
    h ^= v + 0x9E3779B97F4A7C15u + (h << 6) + (h >> 2);
    return h * 0xFF51AFD7ED558CCDu;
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
    const unsigned char *at = bytes + e->offset;
    size_t i = 0;
    for (; i + 8 <= e->length; i += 8)
    {
        litryn_u64 v;
        memcpy(&v, at + i, 8);
        h = litryn_section_hash_mix(h, v);
    }
    litryn_u64 v = 0;
    memcpy(&v, at + i, e->length - i);
    return litryn_section_hash_mix(h, v);
}

#endif
