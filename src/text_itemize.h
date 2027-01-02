#ifndef LITRYN_TEXT_ITEMIZE_H
#define LITRYN_TEXT_ITEMIZE_H

#include "text_sequence.h"
#include "typography.h"

/* A place whose text stands as U+FFFD, and why: a litryn_publishing_hint. */
typedef struct litryn_text_blank
{
    litryn_authored_origin at;
    unsigned hint;
} litryn_text_blank;

/* The one of `all`, apart and in order of place, that holds `at`, or NULL. */
const litryn_text_blank *litryn_text_blank_at(const litryn_text_blank *all, size_t count,
                                              const litryn_authored_origin *at);

typedef struct litryn_text_itemize_work
{
    size_t paragraphs, contexts, fragments, source_spans, source_bytes;
    size_t logical_bytes, items, mapping_pieces, stack_peak;
    size_t kept_chunks; /* Paragraphs taken from the previous itemization's chunks. */
    /* Suppliers of the open chunk read to find a mapping's, a fragment's or a kept chunk's. */
    size_t suppliers_compared;
} litryn_text_itemize_work;

typedef enum litryn_text_itemize_outcome
{
    LITRYN_TEXT_ITEMIZED = 0,
    LITRYN_TEXT_ITEMIZE_INVALID_UTF8,
    LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE,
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
    return p->record->transient && start + length == p->logical_start + p->logical_length;
}

/* A Text's stable identity for the life of its authored domain (its locator's token), or false
 * for none: supplied by whoever knows the domain, so that itemization does not. */
typedef bool (*litryn_text_locate_fn)(void *user, litryn_authored_handle text, litryn_u64 *token);

/* Where a reader's last reads of a view stood: among its chunks, at the one a paragraph begins in,
 * which may be far from what is read of its text, and among their contexts. */
typedef struct litryn_text_near
{
    litryn_text_cursor text, paragraph;
    litryn_typography_cursor contexts;
} litryn_text_near;

typedef struct litryn_text_itemization_view
{
    const litryn_typography_result *typography;
    const litryn_typography_store *contexts; /* The typography's, read by litryn_text_context_at. */
    bool has_source;
    litryn_authored_source_entry source;
    size_t utf8_length;     /* Read through litryn_text_bytes_at. */
    size_t paragraph_count; /* Read through litryn_text_paragraph_at. */
    size_t item_count;      /* Read through litryn_text_item_at. */
    size_t mapping_count;   /* Read through litryn_text_mapping_at. */
    /* Its chunks, when finished: one or more for each paragraph, the last ending where it ends, and
     * one that holds what follows the last paragraph. NULL without one. */
    const litryn_text_sequence *chunks;
    size_t chunk_count;
    /* Where the last read without a cursor of its own stood (litryn_text_view_cursor,
     * litryn_text_context_at), so that the next one near it costs a constant: its itemization's,
     * or a reader's own, which must outlive this copy of the view; NULL for none. */
    litryn_text_near *near;
    /* What its chunks were made with, which outlives every holder of them: also what records
     * held across views beside them are made with. Invalid in a view's records of it. */
    litryn_allocator chunk_allocator;
} litryn_text_itemization_view;

/* The view's own cursor (near), or without one the caller's, zero. */
static inline litryn_text_cursor *litryn_text_view_cursor(const litryn_text_itemization_view *v,
                                                          litryn_text_cursor *own)
{
    return v->near ? &v->near->text : own;
}

/* Context `at` of the view's typography in place (litryn_typography_context_in), by the view's own
 * cursor (near), or without one. */
static inline const litryn_typography_context *
litryn_text_context_at(const litryn_text_itemization_view *v, size_t at)
{
    litryn_typography_cursor own = {0};
    return litryn_typography_context_in(v->contexts, v->near ? &v->near->contexts : &own, at);
}

/* Paragraph i, every number the itemization's; one past the last (its last chunk's, which ends
 * none) has no record. */
static inline litryn_text_paragraph litryn_text_paragraph_at(const litryn_text_itemization_view *v,
                                                             litryn_text_cursor *at, size_t i)
{
    return litryn_text_place_paragraph(litryn_text_place_of_paragraph(at, v->chunks, i));
}

/* The same by the view's own cursor (near), or without one, and what it is alone. */
static inline litryn_text_paragraph litryn_text_paragraph_get(const litryn_text_itemization_view *v,
                                                              size_t i)
{
    litryn_text_cursor at = {0};
    return litryn_text_paragraph_at(v, v->near ? &v->near->paragraph : &at, i);
}

static inline const litryn_text_paragraph_record *
litryn_text_paragraph_of(const litryn_text_itemization_view *v, size_t i)
{
    litryn_text_cursor at = {0};
    return litryn_text_cursor_paragraph(v->near ? &v->near->paragraph : &at, v->chunks, i);
}

/* The context of paragraph i's own text, whose font size is the em of its lengths (LANGUAGE
 * "Relative values"), never that of a format inside it: the block, item, cell or other paragraph
 * scope it stands in, or outside one its story's text as a whole
 * (litryn_typography_body_context). NULL for none. */
const litryn_typography_context *
litryn_text_paragraph_context(const litryn_text_itemization_view *v, size_t i);

/* Whether text of its own paragraph stands right before the block that paragraph `i`, which goes on
 * after one written inside it (litryn_text_paragraph_record.continues), follows: that text's
 * paragraph is the one it goes on from (LANGUAGE §12); without it the block began the paragraph. */
bool litryn_text_paragraph_led(const litryn_text_itemization_view *v, size_t i);

/* The bytes [at, at + length) of the text, which lie together where one chunk holds them; NULL
 * where they lie in two or past the text. They last as the itemization does. A digit read where
 * the text is shown (litryn_text_digits) is a 0 in them. */
static inline const unsigned char *litryn_text_bytes_at(const litryn_text_itemization_view *v,
                                                        litryn_text_cursor *c, size_t at,
                                                        size_t length)
{
    return v->chunks ? litryn_text_sequence_text(v->chunks, c, at, length) : NULL;
}

/* The same wherever they lie, and as they show (litryn_text_sequence_shown). */
static inline litryn_result litryn_text_shown_at(const litryn_text_itemization_view *v,
                                                 litryn_text_cursor *c, size_t at, size_t length,
                                                 litryn_vector *held, const unsigned char **out)
{
    *out = NULL;
    return v->chunks ? litryn_text_sequence_shown(v->chunks, c, at, length, held, out) : LITRYN_OK;
}

/* Byte `at` of the text, zero past it. */
static inline unsigned char litryn_text_byte_at(const litryn_text_itemization_view *v,
                                                litryn_text_cursor *c, size_t at)
{
    const unsigned char *byte = litryn_text_bytes_at(v, c, at, 1);
    return byte ? *byte : 0;
}

/* Whether a forced line break ends where byte `at` stands: its line feed is the byte before, which
 * the text holds for nothing else. */
static inline bool litryn_text_break_before(const litryn_text_itemization_view *v,
                                            litryn_text_cursor *c, size_t at)
{
    return at && litryn_text_byte_at(v, c, at - 1) == '\n';
}

/* The paragraph whose text holds byte `at`, or with `before` the byte before it; SIZE_MAX for
 * none. */
static inline size_t litryn_text_paragraph_holding(const litryn_text_itemization_view *v, size_t at,
                                                   bool before)
{
    litryn_text_cursor c = {0};
    if (before ? !at || at > v->utf8_length : at >= v->utf8_length)
    {
        return SIZE_MAX;
    }
    return litryn_text_cursor_seek_byte(litryn_text_view_cursor(v, &c), v->chunks, at, before)
        ->paragraph;
}

/* The inline object whose OBJECT item starts at logical byte `at`, or NULL. */
static inline const litryn_text_object *litryn_text_object_at(const litryn_text_itemization_view *v,
                                                              size_t at)
{
    size_t start = 0;
    const litryn_text_object *o = litryn_text_sequence_object_holding(v->chunks, at, &start);
    return start == at ? o : NULL;
}

/* Mapping i with every number made the itemization's. */
static inline litryn_text_mapping litryn_text_mapping_at(const litryn_text_itemization_view *v,
                                                         litryn_text_cursor *at, size_t i)
{
    const litryn_text_place *c = litryn_text_place_of_mapping(at, v->chunks, i);
    const litryn_text_mapping_record record = litryn_text_chunk_mapping(c->chunk, i - c->mapping);
    const litryn_text_mapping_record *r = &record;
    const litryn_text_supplier s = litryn_text_place_supplier(c, r->supplier);
    return (litryn_text_mapping){
        .owner = s.owner,
        .generated_start = r->generated_start,
        .generated_length = r->generated_length,
        .text = s.text,
        .fragment_index = r->fragment_index,
        .origin = {.source_entry = r->source_entry,
                   .start = s.origin_base + r->origin_start, /* Modular: exact either way. */
                   .length = r->origin_length,
                   .role = r->origin_role,
                   .occurrence = r->origin_occurrence},
        .context = s.context,
        .logical_start = c->logical + r->logical_start,
        .logical_length = r->logical_length,
        .role = r->role};
}

/* The word or the space of mapping `m` that holds logical byte `at`: one among an item's text
 * (LITRYN_TEXT_ITEM_TEXT) as a mapping that holds nothing else, any other mapping whole. */
litryn_text_mapping litryn_text_mapping_word(const litryn_text_itemization_view *v,
                                             litryn_text_cursor *c, litryn_text_mapping m,
                                             size_t at);

/* Item i with every number made the itemization's. */
static inline litryn_text_item litryn_text_item_at(const litryn_text_itemization_view *v,
                                                   litryn_text_cursor *at, size_t i)
{
    const litryn_text_place *c = litryn_text_place_of_item(at, v->chunks, i);
    const litryn_text_item_record record = litryn_text_chunk_item(c->chunk, i - c->item);
    const litryn_text_item_record *r = &record;
    return (litryn_text_item){
        .kind = r->kind,
        .suppression = r->suppression,
        .logical_start = c->logical + r->logical_start,
        .logical_length = r->logical_length,
        .context = r->mapping_count ? litryn_text_place_context(
                                          c, litryn_text_chunk_supplier(c->chunk, r->first_mapping))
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

/* Whether an item of the chunk at `c` meets the bound. It reads only the record's logical extent:
 * its context, mappings and suppliers are needed when the caller consumes the item, never to find
 * it. */
static inline bool litryn_text_item_reaches(const litryn_text_place *c, size_t i,
                                            litryn_text_item_bound b, size_t x)
{
    const litryn_text_item_record r = litryn_text_chunk_item(c->chunk, i - c->item);
    const size_t start = c->logical + r.logical_start;
    const size_t end = start + r.logical_length;
    return b == LITRYN_TEXT_ITEM_ENDS_PAST         ? end > x
           : b == LITRYN_TEXT_ITEM_ENDS_AT_OR_PAST ? end >= x
                                                   : start >= x;
}

/* The first item meeting the bound (item_count for none). A caller walking forward passes the
 * last answer as `hint` (SIZE_MAX for none): the hint or the item after it is taken when it is
 * the answer. Otherwise the chunk is found by its bytes, then the item by halving its records.
 * *at is left at a chunk for walking forward from the result; *probes counts the items read. */
size_t litryn_text_item_search(const litryn_text_itemization_view *v, litryn_text_cursor *at,
                               litryn_text_item_bound b, size_t x, size_t hint, size_t *probes);

/* What an itemization may take from the story's previous one: its chunks, made under the same
 * authored lineage, how a Text is located (needed to record a chunk that a later itemization may
 * keep, as well as to keep one), and the allocator chunks are made with, which must outlive every
 * holder. */
typedef struct litryn_text_reuse
{
    const litryn_text_sequence *previous;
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
/* Its chunks, which a holder that outlives it and its maker (a display) may hold
 * (litryn_text_sequence_hold); NULL before it is finished. */
const litryn_text_sequence *litryn_text_itemization_chunks(const litryn_text_itemization *);
/* Whether two itemizations' views hold the same inline objects, their notations and artwork
 * names by value. */
bool litryn_text_objects_equal(const litryn_text_itemization_view *,
                               const litryn_text_itemization_view *);
/* Whether two itemizations hold the same bytes, which show the same
 * (litryn_text_sequence_reads_same), items, mappings and paragraphs (litryn_text_paragraph_same),
 * every number the itemization's: the oracle for one that kept chunks (litryn_text_reuse). */
bool litryn_text_itemization_equal(const litryn_text_itemization *,
                                   const litryn_text_itemization *);
/* Borrowed immutable arrays remain valid through result destruction. */
litryn_result litryn_text_itemization_get(const litryn_text_itemization *result,
                                          litryn_text_itemization_view *out);

/* The same by the view's own cursor, or without one: for reads that do not walk. */
static inline litryn_text_item litryn_text_item_get(const litryn_text_itemization_view *v, size_t i)
{
    litryn_text_cursor at = {0};
    return litryn_text_item_at(v, litryn_text_view_cursor(v, &at), i);
}

static inline litryn_text_mapping litryn_text_mapping_get(const litryn_text_itemization_view *v,
                                                          size_t i)
{
    litryn_text_cursor at = {0};
    return litryn_text_mapping_at(v, litryn_text_view_cursor(v, &at), i);
}

#endif
