#ifndef LITRYN_TEXT_ITEMIZE_H
#define LITRYN_TEXT_ITEMIZE_H

#include "typography.h"
#include <limits.h>

typedef enum litryn_text_item_kind
{
    LITRYN_TEXT_ITEM_TEXT = 0,
    LITRYN_TEXT_ITEM_ORDINARY_SPACE,
    LITRYN_TEXT_ITEM_EXPLICIT_SPACE,
    LITRYN_TEXT_ITEM_HARD_BREAK,
    LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY,
    /* An inline object (LANGUAGE §5): one U+FFFC standing for an anchored visual set in its
     * line, of the size and picture its litryn_text_object holds. Never text a font sets. */
    LITRYN_TEXT_ITEM_OBJECT,
    /* A mapping's role only, its item TEXT: a run of authored bytes no UTF-8 holds, standing as
     * one U+FFFD mapped to the whole run (LANGUAGE "Problems and their stand-ins", 3380). */
    LITRYN_TEXT_ITEM_MALFORMED
} litryn_text_item_kind;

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

typedef enum litryn_text_paragraph_kind
{
    LITRYN_TEXT_PARAGRAPH_TEXT,
    LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY
} litryn_text_paragraph_kind;

/* Where a paragraph of an object at its column's top or bottom stands (litryn_text_paragraph
 * .edge): its object's and its caption's paragraphs move there together. */
enum
{
    LITRYN_TEXT_EDGE_NONE = 0,
    LITRYN_TEXT_EDGE_TOP = 1,
    LITRYN_TEXT_EDGE_BOTTOM = 2,
    /* A margin note: its paragraph takes no extent in its column, its object stands in a margin. */
    LITRYN_TEXT_EDGE_OUTSIDE = 3,
    LITRYN_TEXT_EDGE_INSIDE = 4,
    /* A free object: its paragraph takes no extent, as a margin note's, its object stands at its
     * anchor line's column's left edge and top. */
    LITRYN_TEXT_EDGE_FREE = 5
};

/* Whether a paragraph's or an in-line object's edge stands its object beside its anchor line,
 * taking no room there: a margin note or a free object. */
static inline bool litryn_text_edge_beside(unsigned char edge)
{
    return edge == LITRYN_TEXT_EDGE_OUTSIDE || edge == LITRYN_TEXT_EDGE_INSIDE ||
           edge == LITRYN_TEXT_EDGE_FREE;
}

typedef struct litryn_text_paragraph
{
    /* Index in the containing result is the derived Paragraph identity. AUTHORED
     * identifies a real source-flow owner, which may contribute several records.
     * MIXED denotes explicit realization: no sole authored owner is asserted,
     * including generated-only paragraphs. Items/mappings identify contributors. */
    litryn_flow_owner identity;
    litryn_authored_handle owner;
    size_t context;
    size_t logical_start, logical_length;
    size_t first_item, item_count;
    size_t first_mapping, mapping_count;
    litryn_text_paragraph_kind kind;
    /* Its block's paragraph properties: a record of its typography's store, shared and held
     * (litryn_typography_paragraph_intern), or litryn_typography_no_paragraph; never NULL. A
     * writer interns a changed copy and releases the record it had. */
    const litryn_publishing_paragraph *paragraph_defaults;
    /* Its break before is a `\\break`'s (litryn_text_flow_break) where its own `break-before:`
     * starts no page: a page it opens takes no `first:` decorations (LANGUAGE §7). */
    bool written_break;
    litryn_composition_spec paragraph_composition; /* Explicit block-style contribution. */
    /* A caption's (LANGUAGE §8): 1 + where its one line sits when it has one line (start,
     * center, end), its figure's or table's `align`; zero for none. */
    unsigned char lone_placement;
    unsigned heading_level; /* Zero for prose; native semantic block levels 1–6. */
    /* PERSISTENT_EMPTY or transient only; never a Text mapping. */
    litryn_authored_origin marker_origin;
    bool list_marker; /* Generated marker hanging in the next paragraph's indent; no extent. */
    bool object;      /* Block object: a PERSISTENT_EMPTY record with no caret or text. */
    /* Its text holds a run of bytes no UTF-8 holds (a mapping of role LITRYN_TEXT_ITEM_MALFORMED),
     * which the page lists as a problem. */
    bool malformed;
    /* The text after a block written inside its paragraph (LANGUAGE §12): the paragraph goes
     * on, so this part takes no first indent and no space before. */
    bool continues;
    /* With `continues`: text of the same paragraph stands before the block, which this part
     * continues (for tags, LANGUAGE §12); without it the block began the paragraph. */
    bool continues_lead;
    /* A blank line, separator or heading came between this paragraph and the one before. */
    bool separated_before;
    /* It takes no first indent its scope inherits (LANGUAGE §4): the first paragraph of its text,
     * or the one directly after an element whose `indent-after` is false, figures, notes and
     * anchored objects passed over. */
    bool unindented;
    /* The caret's place in a body that shows nothing (LANGUAGE "Empty blocks"), with a
     * zero-length marker at the body's interior: a PERSISTENT_EMPTY record of one line, or the
     * generated number or label the caret stands after, at its text's end (whose marker is the
     * `\\blankline` standing first in the body, when one does). It paints nothing. */
    bool transient;
    litryn_quantity_length object_width, object_height;
    /* With object_artwork an artwork's name (or a drawn picture's key), held in its
     * itemization's names; else the SHA-256 of an image's file path in object_digest, as exact as
     * the path. */
    const char *object_resource;
    unsigned char object_digest[32];
    bool object_artwork; /* object_resource names an \\artwork. */
    /* Its own options size it (LANGUAGE §5): a rectangle, ellipse or line, a bare image, an
     * artwork's use or a group; not a path, whose points do, or a call, which takes none. */
    bool object_sized;
    unsigned char object_fit, object_align; /* An image picture's group fit and content-align. */
    bool object_clip;                       /* Its `clip: bounds`. */
    /* Its `align` in its column (0 start, 1 center, 2 end, 3 outside, 4 inside), with
     * LITRYN_TYPOGRAPHY_OBJECT_ANCHORED when it is an anchored visual, no \figure (no figure
     * number, tag or editor figure), and LITRYN_TYPOGRAPHY_OBJECT_TOP or _BOTTOM at its column's
     * top or bottom, LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE or _INSIDE in a margin,
     * LITRYN_TYPOGRAPHY_OBJECT_FREE beside its anchor line. */
    unsigned short object_place;
    /* A LITRYN_TEXT_EDGE_*: the paragraph is an object's at its column's top or bottom, in a
     * margin or free, or its caption's; zero for every other paragraph. */
    unsigned char edge;
    /* An object's `span` (LANGUAGE §5): 0 none, 2 or more columns, or
     * LITRYN_PUBLISHING_SPAN_ALL. Its paragraph and its caption's take it as their paragraph
     * `span`. */
    unsigned object_span;
    /* An anchored object's `x` and `y` nudge (LANGUAGE §5), with object_nudged: its paint moves
     * by them from where layout places it, which they do not change. */
    bool object_nudged;
    litryn_quantity_length object_nudge[2];
    /* An anchored object's text wrap (LANGUAGE "Text wrap"), kind none without one: on lines of
     * its own it then takes no room in its text, its line sharing its anchor line's place as a
     * margin note's does, and the text goes around its placed box. Its origins are where it is
     * written, which no equality reads. */
    litryn_publishing_wrap object_wrap;
} litryn_text_paragraph;

/* An inline object's box and picture (LANGUAGE §5), at the result-global logical bytes of its
 * OBJECT item: its bottom stands on its line's baseline, its width its advance. */
typedef struct litryn_text_object
{
    size_t logical_start;
    litryn_quantity_length width, height;
    const char *resource;     /* As litryn_text_paragraph.object_resource. */
    unsigned char digest[32]; /* As litryn_text_paragraph.object_digest. */
    bool artwork;
    bool sized; /* As litryn_text_paragraph.object_sized. */
    unsigned char fit, align;
    /* Its `x` and `y` nudge, as litryn_text_paragraph.object_nudge: painted from its cluster's
     * place by them, its cell and line as without them. */
    bool nudged;
    litryn_quantity_length nudge[2];
    bool clip;
    /* A margin note or a free object in its line (LANGUAGE §5): LITRYN_TEXT_EDGE_OUTSIDE, _INSIDE
     * or _FREE, else 0. Its cell and box in the line are empty, so it moves no text; it paints in
     * the page margin beside the line holding it, or a free object at that line's column's left
     * edge and top, its width and height its picture's. `margin_origin` is the
     * construct it is written as, where a note that does not fit is refused; no equality or key
     * reads it, as no other origin of the itemization is. */
    unsigned char margin;
    litryn_authored_origin margin_origin;
    /* A margin note's text wrap (litryn_text_paragraph.object_wrap), kind none without one. */
    litryn_publishing_wrap wrap;
    /* Maths (LANGUAGE §12): no picture; its notation is math_bytes[math_start, + math_length)
     * of the itemization, laid out where it is shaped, in display style for an \equation. Its
     * width and height are then the layout's, and its depth below the baseline too. Its
     * `math-font`, when its context sets one, follows the notation: math_family_length bytes, a
     * family name; none is the release's maths face. */
    bool math, display;
    size_t math_start, math_length, math_family_length;
    /* Inline maths' breaks (math_parse.h): its item is one U+FFFC per piece with one between each
     * two, the space its break discards (litryn_text_object_length); zero for any other object. */
    size_t math_breaks;
} litryn_text_object;

/* The logical bytes of an object's OBJECT item: 3 (one U+FFFC), or for maths with breaks a U+FFFC
 * for each piece and each space between two. */
static inline size_t litryn_text_object_length(const litryn_text_object *o)
{
    return 3u * (2u * o->math_breaks + 1u);
}

typedef struct litryn_text_itemize_work
{
    size_t paragraphs, contexts, fragments, source_spans, source_bytes;
    size_t logical_bytes, items, mapping_pieces, stack_peak;
    size_t kept_chunks; /* Paragraphs taken from the previous itemization's chunks. */
} litryn_text_itemize_work;

typedef enum litryn_text_itemize_outcome
{
    LITRYN_TEXT_ITEMIZED = 0,
    LITRYN_TEXT_ITEMIZE_INVALID_UTF8,
    LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE,
    LITRYN_TEXT_ITEMIZE_UNSUPPORTED_GENERATED_TEXT,
    LITRYN_TEXT_ITEMIZE_INLINE_ONLY,
    LITRYN_TEXT_ITEMIZE_INCOMPLETE_PARAGRAPH
} litryn_text_itemize_outcome;

typedef struct litryn_text_itemization litryn_text_itemization;

typedef struct litryn_text_itemize_report
{
    litryn_text_itemize_outcome outcome;
    litryn_text_itemization *result; /* NULL on semantic refusal. */
    litryn_text_itemize_work work;
} litryn_text_itemize_report;

/* Whether a paragraph's line from logical `start` of `length` holds an empty body's caret: the one
 * line of an empty paragraph, or the last one of the number or label it stands after. */
static inline bool litryn_text_paragraph_caret_line(const litryn_text_paragraph *p, size_t start,
                                                    size_t length)
{
    return p->transient && start + length == p->logical_start + p->logical_length;
}

typedef struct litryn_text_boundary
{
    litryn_flow_owner owner;
    litryn_authored_origin origin;            /* AUTHORED only. */
    size_t generated_start, generated_length; /* GENERATED only. */
    size_t logical_offset;
} litryn_text_boundary;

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
    bool ends;
    size_t origin_start, origin_length;
} litryn_text_fragment_record;

/* A Text's stable identity for the life of its authored domain (its locator's token), or false
 * for none: supplied by whoever knows the domain, so that itemization does not. */
typedef bool (*litryn_text_locate_fn)(void *user, litryn_authored_handle text, litryn_u64 *token);

/* What building a chunk charged, so that taking it charges the same. */
typedef struct litryn_text_chunk_charges
{
    size_t visits, bytes, records, logical;
    size_t fragments, source_spans, source_bytes;
} litryn_text_chunk_charges;

/* One paragraph's records, the ones before it that no paragraph holds (a dropped empty
 * paragraph's suppressed spaces) included, and its bytes: nothing that changes between
 * evaluations, so a later itemization may hold the same chunk (reference counted). A replayable
 * chunk is exactly its paragraph's, built only from authored and trivia fragments and generated
 * text without a title or tab (no heading label with its title, marker, object or other generated
 * form), and records those fragments, each generated text's bytes among them: a paragraph made
 * from them again (litryn_text_flow_paragraph) is the one they made. A keepable chunk is a
 * replayable one with no generated text, verbatim text or heading, and records each supplier's
 * Text locator (litryn_authored_locator token, zero for none): the identity a later walk
 * checks. */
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

struct litryn_text_chunk
{
    litryn_allocator allocator;
    size_t references, bytes_held;
    size_t item_count, mapping_count, byte_count, supplier_count, fragment_count;
    /* Its records, packed or else wide (the other pair NULL): read through
     * litryn_text_chunk_item and litryn_text_chunk_mapping. */
    const litryn_text_item_packed *packed_items;
    const litryn_text_mapping_packed *packed_mappings;
    const litryn_text_item_record *wide_items;
    const litryn_text_mapping_record *wide_mappings;
    const unsigned char *bytes;
    bool keepable, replayable;
    bool line_feed; /* A logical byte of this chunk is LF. */
    /* Its fragments when replayable: a generated text's (domain LITRYN_FLOW_GENERATED) are its
     * bytes, [origin_start, origin_start + origin_length) of `generated`. */
    const litryn_text_fragment_record *fragments;
    const unsigned char *generated;
    size_t generated_length;
    const litryn_u64 *locators; /* Per supplier. */
    litryn_text_chunk_charges charges;
    /* Per supplier, when every record lies within the chunk and every mapping is into the document
     * itself with offsets a signed 64-bit one holds; NULL otherwise. */
    const litryn_text_chunk_reach *reaches;
    bool ordered_suppliers; /* Nonempty logical mappings in supplier order, starts fit. */
    bool unmapped_item;     /* Some item has no mapping. */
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

/* Where a chunk stands in its itemization: the first of each kind of record it holds. */
typedef struct litryn_text_chunk_place
{
    const litryn_text_chunk *chunk;
    size_t logical, item, mapping, supplier;
} litryn_text_chunk_place;

/* The document bytes a chunk's written mappings (non-empty, into the document itself) span:
 * [start, end), start the least of their starts and end the greatest of their ends. A finished
 * itemization's spans are in order of start (a larger span first where two start alike) and nest:
 * two either hold no byte in common or one holds the other, `parent` (SIZE_MAX: none) being the
 * index of the least span holding this one, as a footnote's body is held by the paragraph its
 * \footnote stands in, whose text the realization enters before every body. */
typedef struct litryn_text_source_span
{
    size_t chunk, start, end, parent;
} litryn_text_source_span;

/* Another holder of a chunk (one more reference), and its end: a chunk outlives its itemization
 * while held. The chunk's allocator must outlive every holder. */
void litryn_text_chunk_hold(const litryn_text_chunk *);
void litryn_text_chunk_drop(const litryn_text_chunk *);

typedef struct litryn_text_itemization_view
{
    const litryn_typography_result *typography;
    bool has_source;
    litryn_authored_source_entry source;
    const unsigned char *utf8;
    size_t utf8_length;
    const litryn_text_paragraph *paragraphs;
    size_t paragraph_count;
    size_t item_count;    /* Read through litryn_text_item_at. */
    size_t mapping_count; /* Read through litryn_text_mapping_at. */
    const litryn_text_boundary *boundaries;
    size_t boundary_count;
    /* paragraph_count + 1 chunks: chunk i ends where paragraph i ends; the last holds what
     * follows the last paragraph. */
    const litryn_text_chunk_place *chunks;
    size_t chunk_count;
    const litryn_text_supplier *suppliers;
    size_t supplier_count;
    /* The chunks' spans, each chunk with a written mapping once (span_count of them), when
     * finished and every chunk's reaches are known and its spans nest; NULL otherwise. */
    const litryn_text_source_span *spans;
    size_t span_count;
    const litryn_text_object *objects; /* In logical order, one per OBJECT item. */
    size_t object_count;
    const unsigned char *math_bytes; /* The maths objects' notations. */
    size_t math_bytes_length;
    /* What its chunks were made with, which outlives every holder of them: also what records
     * held across views beside them are made with. Invalid in a view's records of it. */
    litryn_allocator chunk_allocator;
} litryn_text_itemization_view;

/* Where byte `at` of the document itself lies in the text: in the written mapping starting last at
 * or before it (of two starting alike, the one giving the greater position), its position `at`
 * less its start past the mapping's, its end at most; false when none starts there, or no written
 * mapping ends at or after it. Text after a footnote's mark is therefore the text's, though every
 * note body before it lies later in logical order. With spans, the span starting last at or before
 * `at` is found by halving and then, while one ends before `at`, the span holding it: as many as
 * spans nest, each chunk's mappings read; *visited (optional) adds the spans halved over and the
 * mappings read. Without, every mapping is read. */
bool litryn_text_source_position(const litryn_text_itemization_view *, size_t at, size_t *position,
                                 size_t *visited);
/* Oracle: the same from every written mapping of every chunk, without spans. */
bool litryn_text_source_position_read_all(const litryn_text_itemization_view *, size_t at,
                                          size_t *position);

/* Before: the written mapping starting last at or before byte `at` of the document, *position its
 * place for `at`, its end at most, and *held whether it holds `at` (at its start or end, or inside
 * it where it is written as it reads, its bytes as many as its text's: not inside an atom's name):
 * litryn_text_source_position without requiring one to end at or after `at`, so that a place no
 * written mapping holds (an empty paragraph's, a gap's) is near the text before it. False when
 * there is none. It halves over the spans as litryn_text_source_position does and reads every
 * mapping without them; *visited (optional) adds the spans halved over and the mappings read. */
bool litryn_text_source_before(const litryn_text_itemization_view *, size_t at, size_t *position,
                               bool *held, size_t *visited);
/* Around: before's mapping (*before, *held, returning whether there is one) and, where none holds
 * `at`, from the same halving the one starting first at or after it (of two alike, the earlier in
 * the text), *after its place and *later whether there is one (false where one holds `at`): the
 * text on each side of a place no written mapping holds. It reads too the first span starting
 * past `at`. */
bool litryn_text_source_around(const litryn_text_itemization_view *, size_t at, size_t *before,
                               bool *held, size_t *after, bool *later, size_t *visited);

/* The first inline object at or after logical byte `at` (object_count for none). */
static inline size_t litryn_text_object_from(const litryn_text_itemization_view *v, size_t at)
{
    size_t lo = 0;
    size_t hi = v->object_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (v->objects[mid].logical_start < at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* The inline object whose OBJECT item holds logical byte `at`, or NULL. */
static inline const litryn_text_object *
litryn_text_object_holding(const litryn_text_itemization_view *v, size_t at)
{
    const size_t i = litryn_text_object_from(v, at + 1);
    const litryn_text_object *o = i ? &v->objects[i - 1] : NULL;
    return o && at - o->logical_start < litryn_text_object_length(o) ? o : NULL;
}

/* The inline object whose OBJECT item starts at logical byte `at`, or NULL. */
static inline const litryn_text_object *litryn_text_object_at(const litryn_text_itemization_view *v,
                                                              size_t at)
{
    const size_t i = litryn_text_object_from(v, at);
    return i < v->object_count && v->objects[i].logical_start == at ? &v->objects[i] : NULL;
}

/* The chunk holding record i of a kind: *at's, or the next one's (a caller walking forward keeps
 * *at), or else found by binary search. `first` gives a chunk's first record of the kind. */
static inline size_t litryn_text_chunk_find(const litryn_text_itemization_view *v, size_t *at,
                                            size_t i, bool mappings)
{
#define LITRYN_CHUNK_FIRST(c) (mappings ? v->chunks[c].mapping : v->chunks[c].item)
    const size_t n = v->chunk_count;
    size_t c = *at;
    if (c < n && LITRYN_CHUNK_FIRST(c) <= i && (c + 1 == n || LITRYN_CHUNK_FIRST(c + 1) > i))
    {
        return c;
    }
    if (c + 1 < n && LITRYN_CHUNK_FIRST(c + 1) <= i &&
        (c + 2 == n || LITRYN_CHUNK_FIRST(c + 2) > i))
    {
        *at = c + 1;
        return c + 1;
    }
    /* The last chunk whose first record is at or before i. */
    size_t lo = 0;
    size_t hi = n - 1;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo + 1) / 2;
        if (LITRYN_CHUNK_FIRST(mid) <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid - 1;
        }
    }
#undef LITRYN_CHUNK_FIRST
    *at = lo;
    return lo;
}

static inline size_t litryn_text_chunk_of_item(const litryn_text_itemization_view *v, size_t *at,
                                               size_t i)
{
    return litryn_text_chunk_find(v, at, i, false);
}

static inline size_t litryn_text_chunk_of_mapping(const litryn_text_itemization_view *v, size_t *at,
                                                  size_t i)
{
    return litryn_text_chunk_find(v, at, i, true);
}

/* Mapping i with every number made the itemization's. */
static inline litryn_text_mapping litryn_text_mapping_at(const litryn_text_itemization_view *v,
                                                         size_t *at, size_t i)
{
    const litryn_text_chunk_place *c = &v->chunks[litryn_text_chunk_of_mapping(v, at, i)];
    const litryn_text_mapping_record record = litryn_text_chunk_mapping(c->chunk, i - c->mapping);
    const litryn_text_mapping_record *r = &record;
    const litryn_text_supplier *s = &v->suppliers[c->supplier + r->supplier];
    return (litryn_text_mapping){
        .owner = s->owner,
        .generated_start = r->generated_start,
        .generated_length = r->generated_length,
        .text = s->text,
        .fragment_index = r->fragment_index,
        .origin = {.source_entry = r->source_entry,
                   .start = s->origin_base + r->origin_start, /* Modular: exact either way. */
                   .length = r->origin_length,
                   .role = r->origin_role,
                   .occurrence = r->origin_occurrence},
        .context = s->context,
        .logical_start = c->logical + r->logical_start,
        .logical_length = r->logical_length,
        .role = r->role};
}

/* Item i with every number made the itemization's. */
static inline litryn_text_item litryn_text_item_at(const litryn_text_itemization_view *v,
                                                   size_t *at, size_t i)
{
    const litryn_text_chunk_place *c = &v->chunks[litryn_text_chunk_of_item(v, at, i)];
    const litryn_text_item_record record = litryn_text_chunk_item(c->chunk, i - c->item);
    const litryn_text_item_record *r = &record;
    return (litryn_text_item){
        .kind = r->kind,
        .suppression = r->suppression,
        .logical_start = c->logical + r->logical_start,
        .logical_length = r->logical_length,
        .context =
            r->mapping_count
                ? v->suppliers[c->supplier + litryn_text_chunk_supplier(c->chunk, r->first_mapping)]
                      .context
                : 0,
        .first_mapping = c->mapping + r->first_mapping,
        .mapping_count = r->mapping_count};
}

/* What an item search finds: the first item whose end is past x, whose end reaches x, or whose
 * start reaches x. Items are ordered and do not overlap, so each holds for a suffix of them. */
typedef enum litryn_text_item_bound
{
    LITRYN_TEXT_ITEM_ENDS_PAST,
    LITRYN_TEXT_ITEM_ENDS_AT_OR_PAST,
    LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST
} litryn_text_item_bound;

/* Bounds read only a record's logical extent. Its context, mappings and
 * suppliers are needed when the caller consumes the item, never to find it. */
static inline bool litryn_text_item_reaches(const litryn_text_itemization_view *v, size_t *at,
                                            size_t i, litryn_text_item_bound b, size_t x)
{
    const litryn_text_chunk_place *c = &v->chunks[litryn_text_chunk_of_item(v, at, i)];
    const litryn_text_item_record r = litryn_text_chunk_item(c->chunk, i - c->item);
    const size_t start = c->logical + r.logical_start;
    const size_t end = start + r.logical_length;
    return b == LITRYN_TEXT_ITEM_ENDS_PAST         ? end > x
           : b == LITRYN_TEXT_ITEM_ENDS_AT_OR_PAST ? end >= x
                                                   : start >= x;
}

/* The first item meeting the bound (item_count for none). A caller walking forward passes the
 * last answer as `hint` (SIZE_MAX for none): the hint or the item after it is taken when it is
 * the answer. Otherwise the chunks are searched by their first items, then the one chunk's
 * records, so no probe searches the chunks again. *at is left at a chunk for walking forward
 * from the result; *probes counts the items read. */
static inline size_t litryn_text_item_search(const litryn_text_itemization_view *v, size_t *at,
                                             litryn_text_item_bound b, size_t x, size_t hint,
                                             size_t *probes)
{
    const size_t n = v->chunk_count;
    if (!v->item_count || !n)
    {
        return v->item_count;
    }
    if (hint < v->item_count)
    {
        ++*probes;
        if (litryn_text_item_reaches(v, at, hint, b, x))
        {
            if (!hint)
            {
                return hint;
            }
            ++*probes;
            if (!litryn_text_item_reaches(v, at, hint - 1, b, x))
            {
                return hint;
            }
        }
        else
        {
            if (hint + 1 == v->item_count)
            {
                return v->item_count;
            }
            ++*probes;
            if (litryn_text_item_reaches(v, at, hint + 1, b, x))
            {
                return hint + 1;
            }
        }
    }
    /* The last chunk whose first item exists and falls short: its successors' first items reach
     * (or there are none), and the chunk holds every item from its first to theirs. */
    size_t lo = 0;
    size_t hi = n;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        size_t c = mid;
        const size_t first = v->chunks[mid].item;
        bool reaches = true;
        if (first < v->item_count)
        {
            ++*probes;
            reaches = litryn_text_item_reaches(v, &c, first, b, x);
        }
        if (reaches)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1;
        }
    }
    if (!lo)
    {
        *at = 0;
        return 0; /* Chunk 0's first item is item 0, and it reaches. */
    }
    const size_t c = lo - 1;
    size_t low = v->chunks[c].item + 1;
    size_t high = lo < n ? v->chunks[lo].item : v->item_count;
    *at = c;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        ++*probes;
        if (litryn_text_item_reaches(v, at, mid, b, x))
        {
            high = mid;
        }
        else
        {
            low = mid + 1;
        }
    }
    return low;
}

/* An itemization's keepable chunks, held for the story's next itemization, found by their first
 * Text's locator (a token two chunks share names neither). The set holds each chunk, so it may
 * outlive the itemization; it was made under one authored lineage, and only an itemization of
 * the same lineage may take from it. */
typedef struct litryn_text_chunk_set litryn_text_chunk_set;
litryn_result litryn_text_chunk_set_create(litryn_allocator, const litryn_text_itemization *,
                                           litryn_text_chunk_set **out);
void litryn_text_chunk_set_destroy(litryn_text_chunk_set *);

/* What an itemization may take from the story's previous one: its chunk set (same lineage), how
 * a Text is located (needed to record a chunk that a later itemization may keep, as well as to
 * keep one), and the allocator chunks are made with, which must outlive every holder. */
typedef struct litryn_text_reuse
{
    const litryn_text_chunk_set *previous;
    litryn_text_locate_fn locate;
    void *locate_user;
    litryn_allocator chunks;
} litryn_text_reuse;

/* Oracle: itemization from a typography result alone, which content realization is compared
 * with. Read-only materialization of complete resolved Paragraphs. Owns bytes
 * and records; borrows typography (which borrows authored). No source/CST pointer
 * survives. SourceId-to-object binding follows the authored caller-owned contract.
 * Inputs must stay immutable during the call, including allocator callbacks.
 * Compaction is allowed, revision changes are not. Partial Paragraph projections
 * refuse rather than inventing semantic edges. Operational failure preserves *out;
 * semantic refusal returns a diagnostic with no partial result. */
litryn_result litryn_text_itemize(litryn_allocator allocator, const litryn_source *source,
                                  litryn_source_id source_id,
                                  const litryn_typography_result *typography,
                                  litryn_text_itemize_report *out);
void litryn_text_itemization_destroy(litryn_text_itemization *result);
/* A finished itemization's chunk places and suppliers, with the chunks they place: what finds a
 * document byte's place in its text (litryn_text_source_position), held apart from the
 * itemization by a holder that outlives it and its maker (a display). Made with the itemization's
 * chunk allocator, which must outlive every holder; one per itemization. */
typedef struct litryn_text_source_index litryn_text_source_index;
/* The itemization's; NULL before it is finished. */
const litryn_text_source_index *
litryn_text_itemization_source_index(const litryn_text_itemization *);
/* Another holder of an index, and its end: the last frees it and lets its chunks go. */
void litryn_text_source_index_hold(const litryn_text_source_index *);
void litryn_text_source_index_drop(const litryn_text_source_index *);
/* Whether the index was made with `allocator`. */
bool litryn_text_source_index_made_with(const litryn_text_source_index *, litryn_allocator);
/* The unique paragraph whose main-source marker starts at this byte, or SIZE_MAX.
 * A page lookup hint only. The publication still has to prove an editable stop. */
size_t litryn_text_source_marker(const litryn_text_source_index *, size_t at, size_t *visited);
/* A view of the index for source queries, with only chunks, suppliers and written spans. */
litryn_text_itemization_view litryn_text_source_index_view(const litryn_text_source_index *);
/* Whether two itemizations' views hold the same inline objects, their notations and artwork
 * names by value. */
bool litryn_text_objects_equal(const litryn_text_itemization_view *,
                               const litryn_text_itemization_view *);
/* Whether two itemizations hold the same bytes, paragraphs' extents and records, every number
 * the itemization's: the oracle for one that kept chunks (litryn_text_reuse). */
bool litryn_text_itemization_equal(const litryn_text_itemization *,
                                   const litryn_text_itemization *);
/* Borrowed immutable arrays remain valid through result destruction. */
litryn_result litryn_text_itemization_get(const litryn_text_itemization *result,
                                          litryn_text_itemization_view *out);

/* The same without a cursor kept: for reads that do not walk. */
static inline litryn_text_item litryn_text_item_get(const litryn_text_itemization_view *v, size_t i)
{
    size_t at = 0;
    return litryn_text_item_at(v, &at, i);
}

static inline litryn_text_mapping litryn_text_mapping_get(const litryn_text_itemization_view *v,
                                                          size_t i)
{
    size_t at = 0;
    return litryn_text_mapping_at(v, &at, i);
}

#endif
