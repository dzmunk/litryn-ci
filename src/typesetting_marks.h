#ifndef LITRYN_TYPESETTING_MARKS_H
#define LITRYN_TYPESETTING_MARKS_H
#include "blocks.h"
#include "edit_map.h"
#include "text_itemize.h"
#include "typesetting_origin.h"

/* What a supplier of a paragraph's text (litryn_text_supplier) gives its shaping beyond its bytes,
 * read from its typography context. No hole in it: equal styles are equal bytes. */
typedef struct litryn_shape_style
{
    /* Its context's values record by its address, zero without a context: one record among the
     * stores that share theirs (litryn_typography_identity_shares). */
    litryn_u64 values;
    litryn_u64 twin; /* The same of its first line's style (sign_first_line), zero for none. */
    /* The scripts holding it (litryn_typography_script_body), and how many. */
    litryn_u64 raised;
    litryn_u32 depth;
    /* The first supplier in the same context; one more than the first in the same outermost
     * script, and in the same outermost \\nobreak body, zero for none. */
    litryn_u32 first, script, nobreak;
} litryn_shape_style;

/* Bytes of a signature. */
typedef struct litryn_shape_span
{
    litryn_u32 start, end;
} litryn_shape_span;

/* What one chunk of a paragraph's text gives its shaping: its part of the paragraph's signature,
 * but for what of it the chunk stands for. The marks of paragraphs with this text hold it
 * together, so nothing writes it once one of them does. */
typedef struct litryn_shape_piece
{
    litryn_allocator allocator;
    size_t references;
    size_t length; /* Of its bytes. */
    /* How many of them say its chunk (litryn_shape_sign_records): none where it holds the chunk,
     * which is read instead. */
    size_t records;
    /* Its chunk, held while the piece is, so that a chunk compared by address
     * (litryn_shape_same_signature, same_identity) is never another's; NULL where the piece may
     * not hold it (holdable). Where the paragraph's text lies in it. */
    const litryn_text_chunk *chunk;
    size_t chunk_logical, chunk_item, logical_length, item_count;
    size_t digits; /* Of its chunk (litryn_text_chunk.digits), all in the paragraph. */
    bool refaced;  /* Whether a first line's style can give its letters other faces. */
    /* Its suppliers' styles, and what of the bytes says each of its inline objects, in order. */
    const litryn_shape_style *styles;
    const litryn_shape_span *objects;
    size_t style_count, object_count;
    unsigned char bytes[];
} litryn_shape_piece;

/* The scopes a supplier's text stands in: its context, the outermost script and the outermost
 * \\nobreak body. */
enum litryn_shape_scope
{
    LITRYN_SHAPE_OWN,
    LITRYN_SHAPE_SCRIPT,
    LITRYN_SHAPE_NOBREAK,
    LITRYN_SHAPE_SCOPES
};

/* A piece in its paragraph, and for each scope a bit: whether its first item stands in the one, or
 * outside of any, as the item before it does. */
typedef struct litryn_shape_link
{
    litryn_shape_piece *piece;
    unsigned joins;
} litryn_shape_link;

/* What one paragraph was shaped from (litryn_typesetting_request.retain), its signature: a piece
 * for each chunk of its text, and what it has as a whole. The results that keep the paragraph hold
 * it together, so nothing writes it once one of them does. */
typedef struct litryn_shape_mark
{
    litryn_allocator allocator;
    size_t references;
    litryn_typesetting_origin origin; /* Records this shaping made, not part of its signature. */
    size_t length;                    /* Of the bytes that say what it has as a whole. */
    size_t tabs; /* How many of them are its tab stops, which its tabs' runs carry. */
    /* Signed from its chunks, their places, its styles and its plan inputs alone: with its chunks
     * held and no drop cap, inline object or first-line style, so that within one store its styles
     * and plan inputs being the same make its signature the same (same_identity). */
    bool simple;
    litryn_u64 epoch; /* Addresses in its styles are valid only in this record pool. */
    const litryn_shape_link *pieces; /* In order, each held. */
    size_t piece_count;
    size_t logical_length, item_count; /* Theirs together. */
    /* A first-line paragraph's form byte (sign_first_line), SIZE_MAX for none: zero as signed,
     * one once shaped as a probe, so that a later call never keeps the probe. */
    size_t form;
    /* What of its bytes says what else chooses its first line's end; whether that line's style can
     * give its letters other faces; and how much of its text, from its start, chose the end
     * (litryn_shape_decided). The last is what this shaping found, not part of its signature. */
    size_t line, line_length, read;
    bool refaced;
    /* What of the bytes says its drop cap (sign_cap). */
    size_t cap, cap_length;
    unsigned char bytes[];
} litryn_shape_mark;

/* A paragraph signed while whether it is kept is not yet known (same_pair): where it now is,
 * SIZE_MAX for none, and its mark. */
typedef struct litryn_shape_probe
{
    size_t at;
    litryn_shape_mark *mark;
} litryn_shape_probe;

/* A piece of what `facts` says with these bytes, styles (litryn_shape_style) and objects
 * (litryn_shape_span), holding its chunk: the caller's one reference. */
litryn_result litryn_shape_piece_make(litryn_allocator, const litryn_shape_piece *facts,
                                      const litryn_vector *bytes, const litryn_vector *styles,
                                      const litryn_vector *objects, litryn_shape_piece **out);
void litryn_shape_piece_drop(litryn_shape_piece *);
/* A mark of what `facts` says with these bytes, holding these pieces (litryn_shape_link), whose
 * lengths it adds up: the caller's one reference. */
litryn_result litryn_shape_mark_make(litryn_allocator, const litryn_shape_mark *facts,
                                     const litryn_vector *bytes, const litryn_vector *pieces,
                                     litryn_shape_mark **out);
void litryn_shape_mark_drop(litryn_shape_mark *);

/* A signature's bytes on their way to `out`, gathered in a small buffer and appended a buffer at a
 * time (a number at a time cost most of the signing). */
typedef struct litryn_shape_signer
{
    litryn_vector *out;
    size_t n;
    unsigned char buffer[1024];
} litryn_shape_signer;

litryn_result litryn_shape_sign_bytes(litryn_shape_signer *, const void *bytes, size_t length);
/* Numbers as base-128 digits, low first, the last without its high bit: self-delimiting, so equal
 * signatures are equal numbers and bytes, and most numbers of a signature take one byte. */
litryn_result litryn_shape_sign_numbers(litryn_shape_signer *, const litryn_u64 *values,
                                        size_t count);
litryn_result litryn_shape_sign_number(litryn_shape_signer *, litryn_u64 value);
/* How many bytes `out` has with those gathered; and those appended. */
size_t litryn_shape_signed(const litryn_shape_signer *);
litryn_result litryn_shape_sign_end(litryn_shape_signer *);

/* A paragraph's shaping inputs, exactly. Shaping reads nothing else of the story (a shaper's
 * context ends at the paragraph; fonts are the caller's immutable resources), so equal signatures
 * give records equal but for position. The signature also holds what a paragraph's key has beyond
 * its shaping (paragraph_key.h: the paragraph's kind, its one line's placement and its
 * composition, each mapping's typography and decoration), so a paragraph kept keeps its key. A
 * field the key gains belongs here as well.
 *
 * Of each of its pieces first what the chunk gives, signed here: its bytes, each of its items and
 * mappings relative to it, a mapping's supplier by the chunk's ordinal, and which bytes are digits
 * read where the text is shown, from chunk `c` where piece `p` places the paragraph's text, which
 * lies in the chunk. A chunk's records never change, so this part is the same whenever the chunk
 * and the place are. Then what one evaluation adds, which the shaping signs (sign_piece), and what
 * the paragraph has as a whole (sign_one). */
litryn_result litryn_shape_sign_records(const litryn_text_chunk *c, const litryn_shape_piece *p,
                                        litryn_shape_signer *);
/* Whether two marks' signatures are equal, piece by piece: two chunk parts are equal when they are
 * of one chunk at one place, or of two that say the same; where a piece holds none, compared as
 * signed, into the two scratch vectors. */
litryn_result litryn_shape_same_signature(const litryn_shape_mark *a, const litryn_shape_mark *c,
                                          litryn_vector scratch[2], bool *same);

/* An item of a paragraph's text as its shaping reads it: the supplier of its first mapping,
 * UINT32_MAX for none, and where its mappings are, the first of them in its piece's chunk or, where
 * that is not held, in the piece's bytes. */
typedef struct litryn_shape_item
{
    litryn_u32 length, supplier, mapping_count;
    litryn_text_item_kind kind;
    size_t mappings;
} litryn_shape_item;

/* A paragraph's text as its mark says it, and its items, NULL where they are read in its pieces'
 * chunks. */
typedef struct litryn_shape_text
{
    const litryn_shape_mark *mark;
    const litryn_shape_item *items;
} litryn_shape_text;

/* The text of a mark, its items in `items` (litryn_shape_item) where a piece holds no chunk. */
litryn_result litryn_shape_text_of(const litryn_shape_mark *, litryn_vector *items,
                                   litryn_shape_text *out);
/* How many bytes two texts have in common from their start, or to their end, at most `limit`: the
 * same characters of the same kinds in the same styles, those of a space's every supplier, of the
 * same scripts and \\nobreak bodies alike, with the same objects, tabs only where all their stops
 * are the same, and digits read where the text is shown only where both hold their chunks, or with
 * `numbers` any digit for any other; from their start, where a first line stands, in the same
 * styles there too. Both marks must be of one
 * record pool (litryn_shape_mark.epoch). White space taken away at their end that one of them has
 * alone is no part of it, `apart` items of each: item apart[0] + k from that side stands for item
 * apart[1] + k of the other. */
size_t litryn_shape_text_common(const litryn_shape_text *was, const litryn_shape_text *now,
                                bool to_end, bool numbers, size_t limit, size_t apart[2]);

/* The marks of a result's paragraphs in order: litryn_shape_mark *, each held. */
litryn_result litryn_shape_marks_init(litryn_blocks *marks, litryn_allocator);
const litryn_shape_mark *litryn_shape_mark_at(const litryn_blocks *marks, size_t i);
/* Fills an empty `marks` with those of `was` (NULL for none), but for its paragraphs in `runs`
 * (litryn_edit_range), whose places the marks of `made` (litryn_shape_mark *) take in order, and
 * for those now at the places `replaced` (litryn_shape_probe) names in ascending order, which have
 * its marks instead. Every one of `made` and `replaced` has a place. */
litryn_result litryn_shape_marks_follow(litryn_blocks *marks, const litryn_blocks *was,
                                        const litryn_vector *runs, const litryn_vector *made,
                                        const litryn_vector *replaced);
#endif
