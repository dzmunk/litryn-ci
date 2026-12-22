#ifndef LITRYN_CONTENT_RANGE_H
#define LITRYN_CONTENT_RANGE_H
#include "content_realize.h"
#include "litryn/vector.h"

/* Where chunk `j` of the last realization starts in each numbering, and with an item of the text
 * first in it, that item's occurrence, place among the text's items and first context: the
 * contexts each item appends follow the ones before it, its own first. Past the last chunk, the
 * counts. False when the chunk begins with no item. */
typedef struct litryn_content_base
{
    size_t logical, item, mapping, supplier, boundary, occurrence, context, edge;
} litryn_content_base;

/* The output of a resumed walk, borrowed for one range. All arrays remain
 * destructible on refusal or allocation failure. */
typedef struct litryn_content_range
{
    const litryn_content_realized *last;
    litryn_edit_index source;
    size_t first, end, child;
    litryn_content_base from, to;
    litryn_text_itemization *items;
    litryn_typography_store *store;
    litryn_vector *occurrences, *identities;
} litryn_content_range;

/* Materialize the driver's taken range [first, end). No matching here.
 * Refuse if a held record would refer into a replacement. */
litryn_result litryn_content_range_take(const litryn_content_range *range, bool *refused);

static inline const litryn_content_occurrence *
litryn_content_previous_occurrence(const litryn_content_realized *last, size_t i)
{
    return (const litryn_content_occurrence *)(const void *)(last->occurrences + i * last->stride);
}

static inline bool litryn_content_positioned(const litryn_text_supplier *t)
{
    return t->owner.domain == LITRYN_FLOW_AUTHORED || t->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA;
}

/* Both replayed and resumed walks move the same source-bearing records.
 * Only document origins participate in this edit. */
static inline bool litryn_content_move_marker(const litryn_edit_index *source,
                                              litryn_text_paragraph *p)
{
    litryn_authored_origin *o = &p->marker_origin;
    return !(p->transient || p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY) ||
           o->source_entry != 0 ||
           litryn_edit_index_side(source, o->start, &o->start) != LITRYN_EDIT_INSIDE;
}

static inline bool litryn_content_move_boundary(const litryn_edit_index *source,
                                                litryn_text_boundary *b)
{
    return b->owner.domain == LITRYN_FLOW_GENERATED || b->origin.source_entry != 0 ||
           litryn_edit_index_side(source, b->origin.start, &b->origin.start) != LITRYN_EDIT_INSIDE;
}

static inline bool litryn_content_move_supplier(const litryn_edit_index *source,
                                                litryn_text_supplier *s, bool mapped)
{
    return !mapped || !litryn_content_positioned(s) ||
           litryn_edit_index_side(source, s->origin_base, &s->origin_base) != LITRYN_EDIT_INSIDE;
}
#endif
