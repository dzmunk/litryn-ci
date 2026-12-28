/* What the packet's encoders and readers share (native_inspection_packet.h): little-endian fields,
 * the sizes of their records and the checks a reader makes of a page's. */
#ifndef LITRYN_NATIVE_PACKET_INTERNAL_H
#define LITRYN_NATIVE_PACKET_INTERNAL_H

#include "native_inspection_packet.h"
#include "native_packet_numbers.h"
#include <stdint.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)
#define REQUIRE(test) \
    do \
    { \
        if (!(test)) \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
    } while (0)

#define PAGE_BOX 64u
#define BEND 64u /* A turned cell's bend: axes, place and anchor, eight i64. */

/* The publication packet (OUTPUT "Publication packet (version 21)"). */
#define PACKET_MAGIC "LNI\025LE\0\0"
#define TEXT_ENTRY 20u     /* A text's lines, targets, groups, components; its first frame. */
#define NOTES_ENTRY 28u    /* A text with notes, and where their NUMBERS but the clusters start. */
#define COMPONENT_ENTRY 8u /* A component's parent and end, in its text's numbers. */
#define PAGE_COUNTS 16u    /* After the box: lines, runs, copies and their components. */
#define PAGE_HEAD (PAGE_BOX + PAGE_COUNTS)
#define RUN_ENTRY 72u      /* Its text, copy, lines and flow, then its NUMBERS. */
#define RUN_NUMBERS 16u    /* Where these start. */
#define LINE_BOX_ENTRY 32u /* In a framed publication. */
#define LINE_ENTRY 68u     /* Extent, the five numbers from its clusters on, four counts. */
#define LINE_REGION 52u
#define LINE_CELL 56u
#define NONE32 UINT32_MAX

static inline void put(unsigned char *p, litryn_u64 v)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        p[i] = (unsigned char)(v & 255u);
        v >>= 8;
    }
}

static inline litryn_u64 get(const unsigned char *p)
{
    litryn_u64 v = 0;
    for (unsigned i = 8; i; --i)
    {
        v = (v << 8) | p[i - 1];
    }
    return v;
}

static inline void put32(unsigned char *p, litryn_u32 v)
{
    p[0] = (unsigned char)(v & 255u);
    p[1] = (unsigned char)((v >> 8) & 255u);
    p[2] = (unsigned char)((v >> 16) & 255u);
    p[3] = (unsigned char)(v >> 24);
}

static inline litryn_u32 get32(const unsigned char *p)
{
    return (litryn_u32)p[0] | ((litryn_u32)p[1] << 8) | ((litryn_u32)p[2] << 16) |
           ((litryn_u32)p[3] << 24);
}

static inline litryn_i64 signed_value(litryn_u64 v)
{
    return v <= INT64_MAX ? (litryn_i64)v : -1 - (litryn_i64)(UINT64_MAX - v);
}

static inline litryn_result size_value(litryn_u64 n, size_t *out)
{
    if (n > SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (size_t)n;
    return LITRYN_OK;
}

/* A record's 32-bit index (litryn_inspection_region): refused past the width. */
static inline litryn_result index_value(litryn_u64 n, litryn_u32 *out)
{
    if (n >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_u32)n;
    return LITRYN_OK;
}

static inline litryn_result add(size_t *n, size_t count, size_t width, size_t limit)
{
    if (*n > limit || count > (limit - *n) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *n += count * width;
    return LITRYN_OK;
}

/* What the texts so far count, which is where the next one's numbers start, with text `t` too. */
static inline void count_text(litryn_u64 counted[NUMBERS], const litryn_inspection_text *t)
{
    counted[NUMBER_ORDER] += t->lines;
    counted[NUMBER_TARGET] += t->targets;
    counted[NUMBER_GROUP] += t->groups;
    counted[NUMBER_COMPONENT] += t->components;
}

static inline void put_bend(unsigned char *p, const litryn_native_edit_bend *b)
{
    const litryn_i64 v[8] = {b->axes[0],  b->axes[1],  b->axes[2],   b->axes[3],
                             b->place[0], b->place[1], b->anchor[0], b->anchor[1]};
    for (size_t k = 0; k < 8; ++k)
    {
        put(p + k * 8, (litryn_u64)v[k]);
    }
}

static inline void get_bend(const unsigned char *p, litryn_native_edit_bend *b)
{
    for (size_t k = 0; k < 4; ++k)
    {
        b->axes[k] = signed_value(get(p + k * 8));
    }
    for (size_t k = 0; k < 2; ++k)
    {
        b->place[k] = signed_value(get(p + 32 + k * 8));
        b->anchor[k] = signed_value(get(p + 48 + k * 8));
    }
}

void litryn_packet_put_box(unsigned char *p, const litryn_page_box *box);
/* INVALID_ARGUMENT for bytes that are no page's box. */
litryn_result litryn_packet_get_box(const unsigned char *p, litryn_page_box *box);

/* A cell's marks in one number, and back: false for a number no cell has. */
litryn_u64 litryn_packet_cell_flags(const litryn_native_edit_cell *);
bool litryn_packet_cell_marks(litryn_u64 flags, litryn_native_edit_cell *);
/* A region's kind, marks and edit state likewise: `kind` its enumerator, `flags` ordinary 1,
 * layout-generated 2 and direct source 4. */
litryn_u32 litryn_packet_region_flags(const litryn_inspection_region *);
bool litryn_packet_region_marks(litryn_u64 kind, litryn_u64 flags, litryn_u64 edit,
                                litryn_inspection_region *);

/* The flat packet's length for these counts, `bent` of the cells turned: past `cap` it refuses, as
 * the publication packet of the same records does. */
litryn_result litryn_packet_flat_length(const litryn_inspection_descriptors *, size_t cells,
                                        size_t bent, size_t cap, size_t *length);
/* What both encoders read of an inspection and its editing index (NULL: none): the descriptors,
 * their records left in the chunks, the index's counts and the flat length. INVALID_ARGUMENT for
 * two that are not one publication's. */
litryn_result litryn_packet_descriptors(const litryn_native_inspection *,
                                        const litryn_native_edit *, size_t cap,
                                        litryn_inspection_descriptors *, litryn_native_edit_view *,
                                        size_t *length);

/* Whether each placed cell has the region of its cluster with its geometry and target, and each
 * line's regions one page and vertical extent: the records of whole lines in line order. A band of
 * repeated table rows recorded on a line (a blank, read-only region: litryn_inspection_band) has
 * its own extent. Each nonempty array must be present. Each turned cell needs a bend
 * at its own index, including on an empty line. */
litryn_result litryn_packet_associate(const litryn_inspection_region *, size_t region_count,
                                      const litryn_native_edit_cell *,
                                      const litryn_native_edit_bend *, size_t cell_count);
/* The limits of the editing index read beside an inspection that holds `used` bytes. */
litryn_native_edit_limits litryn_packet_edit_limits(const litryn_inspection_limits *, size_t used);

#endif
