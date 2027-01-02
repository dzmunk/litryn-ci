#ifndef LITRYN_TEXT_CHUNK_H
#define LITRYN_TEXT_CHUNK_H

#include "typography.h"
#include <limits.h>
#include <string.h>

typedef enum litryn_text_item_kind
{
    /* Words, with the ordinary spaces written singly between them (litryn_text_item_kind_at). */
    LITRYN_TEXT_ITEM_TEXT = 0,
    /* White space that shows as one space, where it is more than such a space: of several
     * characters, a line's end, or beside a command. */
    LITRYN_TEXT_ITEM_ORDINARY_SPACE,
    LITRYN_TEXT_ITEM_EXPLICIT_SPACE,
    LITRYN_TEXT_ITEM_HARD_BREAK,
    LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY,
    /* An inline object (LANGUAGE §5): one U+FFFC standing for an anchored visual set in its
     * line, of the size and picture its litryn_text_object holds. Never text a font sets. */
    LITRYN_TEXT_ITEM_OBJECT,
    /* A mapping's role only, its item TEXT: a run that is no text (litryn_utf8_no_text_at),
     * standing as one U+FFFD mapped to the whole run (LANGUAGE "Problems and their stand-ins",
     * 3380). */
    LITRYN_TEXT_ITEM_MALFORMED,
    /* A mapping's role only, its item TEXT: what layout failed at, standing as one U+FFFD that no
     * caret enters (litryn_text_blank). */
    LITRYN_TEXT_ITEM_UNSET
} litryn_text_item_kind;

/* Whether a mapping of this role stands as one U+FFFD for what is written there. */
static inline bool litryn_text_stands_as_mark(litryn_text_item_kind role)
{
    return role == LITRYN_TEXT_ITEM_MALFORMED || role == LITRYN_TEXT_ITEM_UNSET;
}

/* What scalar `value` of an item of kind `kind` is: a space among an item's text is an ordinary
 * one, as an exact space and one of a fixed width are never text's U+0020. */
static inline litryn_text_item_kind litryn_text_item_kind_at(litryn_text_item_kind kind,
                                                             litryn_u32 value)
{
    return kind == LITRYN_TEXT_ITEM_TEXT && value == ' ' ? LITRYN_TEXT_ITEM_ORDINARY_SPACE : kind;
}

typedef enum litryn_text_suppression
{
    LITRYN_TEXT_SUPPRESSION_NONE = 0,
    LITRYN_TEXT_SUPPRESSION_PARAGRAPH_START,
    LITRYN_TEXT_SUPPRESSION_PARAGRAPH_END,
    LITRYN_TEXT_SUPPRESSION_HARD_BREAK,
    LITRYN_TEXT_SUPPRESSION_TAB, /* Ordinary spaces next to `\\tab` merge into it (LANGUAGE §4).
                                  */
    /* Ordinary spaces next to `\\space(kind)` merge into it (LANGUAGE §8). */
    LITRYN_TEXT_SUPPRESSION_FIXED_SPACE
} litryn_text_suppression;

typedef struct litryn_text_mapping
{
    litryn_flow_owner owner;
    size_t generated_start, generated_length; /* GENERATED only, relative to native Text. */
    litryn_authored_handle text;
    size_t fragment_index;
    litryn_authored_origin origin; /* Actual contribution, clipped for literal subranges. */
    size_t context;
    size_t logical_start, logical_length; /* Result-global UTF-8 bytes, never source offsets. */
    litryn_text_item_kind role;
} litryn_text_mapping;

typedef struct litryn_text_item
{
    litryn_text_item_kind kind;
    litryn_text_suppression suppression;
    size_t logical_start, logical_length;
    size_t context; /* First supplier for an ordinary sequence. Not a shaping boundary. */
    size_t first_mapping, mapping_count;
} litryn_text_item;

/* What a paragraph's records name that changes from one evaluation to the next: the owner, Text
 * and context of a contribution, and where its first origin starts. Rebuilt every evaluation;
 * a chunk's records name them by their ordinal in their paragraph's table. */
typedef struct litryn_text_supplier
{
    litryn_flow_owner owner;
    litryn_authored_handle text;
    size_t context;
    size_t origin_base; /* Its first record's origin start; records hold theirs from it. */
} litryn_text_supplier;

/* Only these suppliers have source positions. A generated origin cannot
 * supply a base for moving the written records of its chunk. */
static inline bool litryn_text_supplier_positioned(const litryn_text_supplier *s)
{
    return s->owner.domain == LITRYN_FLOW_AUTHORED || s->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA;
}

/* An item relative to its chunk: offsets from the chunk's logical start, mappings from its first.
 * Its context is its first mapping's (an item and its first contributor are made together). */
typedef struct litryn_text_item_record
{
    litryn_text_item_kind kind;
    litryn_text_suppression suppression;
    size_t logical_start, logical_length;
    size_t first_mapping, mapping_count;
} litryn_text_item_record;

/* A mapping relative to its chunk: its supplier by ordinal, its origin from the supplier's base. */
typedef struct litryn_text_mapping_record
{
    size_t supplier;
    size_t generated_start, generated_length;
    size_t fragment_index;
    litryn_u32 source_entry, origin_occurrence;
    litryn_authored_origin_role origin_role;
    size_t origin_start, origin_length;
    size_t logical_start, logical_length;
    litryn_text_item_kind role;
} litryn_text_mapping_record;

/* The same records as a chunk holds them when every number fits 32 bits (a mapping's origin start
 * as a signed offset from its supplier's base): half the bytes. A chunk holding a number that does
 * not fit holds the records above instead. */
typedef struct litryn_text_item_packed
{
    litryn_u32 logical_start, logical_length, first_mapping, mapping_count;
    unsigned char kind, suppression;
} litryn_text_item_packed;

typedef struct litryn_text_mapping_packed
{
    litryn_u32 supplier, generated_start, generated_length, fragment_index, source_entry,
        origin_occurrence;
    int32_t origin_start;
    litryn_u32 origin_length, logical_start, logical_length;
    unsigned char origin_role, role;
} litryn_text_mapping_packed;

/* r packed into *out, or false when a number does not fit (*out then partly written). */
static inline bool litryn_text_item_pack(const litryn_text_item_record *r,
                                         litryn_text_item_packed *out)
{
    if (r->logical_start > UINT32_MAX || r->logical_length > UINT32_MAX ||
        r->first_mapping > UINT32_MAX || r->mapping_count > UINT32_MAX ||
        (unsigned)r->kind > UCHAR_MAX || (unsigned)r->suppression > UCHAR_MAX)
    {
        return false;
    }
    *out = (litryn_text_item_packed){.logical_start = (litryn_u32)r->logical_start,
                                     .logical_length = (litryn_u32)r->logical_length,
                                     .first_mapping = (litryn_u32)r->first_mapping,
                                     .mapping_count = (litryn_u32)r->mapping_count,
                                     .kind = (unsigned char)r->kind,
                                     .suppression = (unsigned char)r->suppression};
    return true;
}

static inline bool litryn_text_mapping_pack(const litryn_text_mapping_record *r,
                                            litryn_text_mapping_packed *out)
{
    /* The origin start is modular: one at most 2^31 below the base wraps to near SIZE_MAX. */
    const size_t o = r->origin_start;
    const bool below = o > (size_t)INT32_MAX;
    if (r->supplier > UINT32_MAX || r->generated_start > UINT32_MAX ||
        r->generated_length > UINT32_MAX || r->fragment_index > UINT32_MAX ||
        (below && SIZE_MAX - o > (size_t)INT32_MAX) || r->origin_length > UINT32_MAX ||
        r->logical_start > UINT32_MAX || r->logical_length > UINT32_MAX ||
        (unsigned)r->origin_role > UCHAR_MAX || (unsigned)r->role > UCHAR_MAX)
    {
        return false;
    }
    *out = (litryn_text_mapping_packed){
        .supplier = (litryn_u32)r->supplier,
        .generated_start = (litryn_u32)r->generated_start,
        .generated_length = (litryn_u32)r->generated_length,
        .fragment_index = (litryn_u32)r->fragment_index,
        .source_entry = r->source_entry,
        .origin_occurrence = r->origin_occurrence,
        .origin_start = below ? (int32_t)(-(int64_t)(SIZE_MAX - o) - 1) : (int32_t)o,
        .origin_length = (litryn_u32)r->origin_length,
        .logical_start = (litryn_u32)r->logical_start,
        .logical_length = (litryn_u32)r->logical_length,
        .origin_role = (unsigned char)r->origin_role,
        .role = (unsigned char)r->role};
    return true;
}

/* A fragment a kept chunk was built from, as nothing that changes between evaluations names it:
 * its supplier by ordinal (SIZE_MAX: it made no record), its origin from the supplier's base.
 * `ends`: the paragraph it stood in ended after it holding nothing, an empty paragraph before the
 * chunk's own whose records the chunk holds (a gap's space before a story's first paragraph). */
typedef struct litryn_text_fragment_record
{
    size_t supplier;
    size_t fragment_index;
    litryn_authored_text_fragment_kind kind;
    litryn_u32 value;
    litryn_flow_domain domain;
    size_t origin_start, origin_length;
} litryn_text_fragment_record;

/* What building a chunk charged, so that taking it charges the same. */
typedef struct litryn_text_chunk_charges
{
    size_t visits, bytes, records, logical;
    size_t fragments, source_spans, source_bytes;
} litryn_text_chunk_charges;

/* One paragraph's records, or of a paragraph in several chunks those of one part of it, the ones
 * before it that no paragraph holds (a dropped empty paragraph's suppressed spaces) included, and
 * its bytes: nothing that changes between evaluations, so a later itemization may hold the same
 * chunk (reference counted). A keepable chunk is exactly its paragraph's, built only from authored
 * and trivia fragments (no generated text, verbatim text, heading, marker or object), and records
 * those fragments and each supplier's Text locator (litryn_authored_locator token, zero for none):
 * the identity a later walk checks. */
typedef struct litryn_text_chunk litryn_text_chunk;

/* What a chunk's mappings and items read of one of its suppliers, fixed when it is built: over its
 * mappings into the document itself (source entry zero), the least origin start of a non-empty
 * one and of an empty one (INT64_MAX: none) and the greatest end, of any and of a non-empty one
 * (INT64_MIN: none), as signed offsets from the supplier's origin base; whether any mapping is its,
 * and whether some item's first mapping is. */
typedef struct litryn_text_chunk_reach
{
    int64_t start, empty_start, end;
    bool mapped, itemed;
    /* In supplier order, the first mapping with logical bytes, relative to the chunk.
     * UINT32_MAX means none. Read only when ordered_suppliers is set. */
    litryn_u32 first_logical;
    int64_t written_end;
} litryn_text_chunk_reach;

/* Digits of a numbered element's label (litryn_semantic_entry.number) in a chunk, all of them that
 * stand together: bytes [start, start + length) of the chunk, each held as a 0, show those from
 * `from` on of the label of `element` (litryn_semantic_element), read where the text is shown
 * (litryn_text_sequence_shown). So a chunk stands while a number in it changes in these alone: the
 * digits set otherwise there than a 0 are bytes of its own (label_digits.h). */
typedef struct litryn_text_digits
{
    litryn_u64 element;
    size_t start, length, from;
} litryn_text_digits;

struct litryn_text_chunk
{
    litryn_allocator allocator;
    size_t references, bytes_held;
    size_t item_count, mapping_count, byte_count, supplier_count, fragment_count, digits_count;
    /* Its records, packed or else wide (the other pair NULL): read through
     * litryn_text_chunk_item and litryn_text_chunk_mapping. */
    const litryn_text_item_packed *packed_items;
    const litryn_text_mapping_packed *packed_mappings;
    const litryn_text_item_record *wide_items;
    const litryn_text_mapping_record *wide_mappings;
    const unsigned char *bytes;       /* Never NULL. */
    const litryn_text_digits *digits; /* In the order of its bytes. */
    bool keepable;
    bool soft_hyphen; /* A character of it is U+00AD. */
    bool malformed;   /* litryn_text_stands_as_mark is true of a mapping of it. */
    /* Of a paragraph in several chunks: whether this one goes on with the paragraph of the chunk
     * before it, and the one after it with this one's. */
    bool goes_on, parted;
    const litryn_text_fragment_record *fragments; /* When keepable, as its locators: */
    const litryn_u64 *locators;                   /* per supplier. */
    litryn_text_chunk_charges charges;
    /* Per supplier, when every record lies within the chunk and every mapping is into the document
     * itself with offsets a signed 64-bit one holds; NULL otherwise. */
    const litryn_text_chunk_reach *reaches;
    bool ordered_suppliers; /* Nonempty logical mappings in supplier order, starts fit. */
};

/* A chunk's item i and mapping i, as their records, and mapping i's supplier. */
static inline litryn_text_item_record litryn_text_chunk_item(const litryn_text_chunk *c, size_t i)
{
    if (c->wide_items)
    {
        return c->wide_items[i];
    }
    const litryn_text_item_packed *p = &c->packed_items[i];
    return (litryn_text_item_record){.kind = (litryn_text_item_kind)p->kind,
                                     .suppression = (litryn_text_suppression)p->suppression,
                                     .logical_start = p->logical_start,
                                     .logical_length = p->logical_length,
                                     .first_mapping = p->first_mapping,
                                     .mapping_count = p->mapping_count};
}

static inline litryn_text_mapping_record litryn_text_chunk_mapping(const litryn_text_chunk *c,
                                                                   size_t i)
{
    if (c->wide_mappings)
    {
        return c->wide_mappings[i];
    }
    const litryn_text_mapping_packed *p = &c->packed_mappings[i];
    return (litryn_text_mapping_record){
        .supplier = p->supplier,
        .generated_start = p->generated_start,
        .generated_length = p->generated_length,
        .fragment_index = p->fragment_index,
        .source_entry = p->source_entry,
        .origin_occurrence = p->origin_occurrence,
        .origin_role = (litryn_authored_origin_role)p->origin_role,
        .origin_start = (size_t)(int64_t)p->origin_start, /* Modular, as a wide one is. */
        .origin_length = p->origin_length,
        .logical_start = p->logical_start,
        .logical_length = p->logical_length,
        .role = (litryn_text_item_kind)p->role};
}

static inline size_t litryn_text_chunk_supplier(const litryn_text_chunk *c, size_t i)
{
    return c->wide_mappings ? c->wide_mappings[i].supplier : c->packed_mappings[i].supplier;
}

/* Whether UTF-8 text holds a soft hyphen (U+00AD, `\\-`). */
static inline bool litryn_text_soft_hyphen(const unsigned char *utf8, size_t length)
{
    for (size_t i = 1; i < length;)
    {
        const unsigned char *at = memchr(utf8 + i, 0xad, length - i);
        if (!at)
        {
            return false;
        }
        i = (size_t)(at - utf8);
        if (utf8[i - 1] == 0xc2u)
        {
            return true;
        }
        ++i;
    }
    return false;
}

/* Another holder of a chunk (one more reference), and its end: a chunk outlives its itemization
 * while held. The chunk's allocator must outlive every holder. */
void litryn_text_chunk_hold(const litryn_text_chunk *);
void litryn_text_chunk_drop(const litryn_text_chunk *);

#endif
