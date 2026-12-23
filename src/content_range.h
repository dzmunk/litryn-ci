#ifndef LITRYN_CONTENT_RANGE_H
#define LITRYN_CONTENT_RANGE_H
#include "content_realize.h"
#include "litryn/vector.h"

/* Reset an initialized map to the source byte ranges of these ordered
 * splices. No splices leaves the map empty. Unknown ranges stay unknown. */
litryn_result litryn_content_source_map(litryn_edit_map *map, const litryn_content_splice *splices,
                                        size_t count);

/* Where a chunk starts in each numbering: its first records, and how many occurrences, contexts
 * and items of the text come before the cut it counts from (litryn_text_base). */
typedef struct litryn_content_base
{
    size_t logical, item, mapping, occurrence, context, child;
} litryn_content_base;

/* The output of a resumed walk, borrowed for one range. All arrays remain
 * destructible on refusal or allocation failure. */
typedef struct litryn_content_range
{
    const litryn_content_realized *last;
    litryn_edit_index source;
    size_t first, end;
    litryn_content_base from, to;
    litryn_text_itemization *items;
    litryn_typography_store *store;
    size_t *restated; /* Counts the chunks' entries written again (litryn_text_build_take). */
} litryn_content_range;

/* Bases displaced by preceding changes. Context and occurrence numbers
 * before the range still refer to the enclosing scope. Deltas are modular. */
typedef struct litryn_content_shift
{
    size_t occurrence, occurrences, context, contexts;
} litryn_content_shift;

/* Materialize the driver's taken range [first, end). No matching here.
 * Refuse if a held record would refer into a replacement. */
litryn_result litryn_content_range_take(const litryn_content_range *range, bool *refused);

/* Both replayed and resumed walks move the same source-bearing records.
 * Only document origins participate in this edit. */
static inline bool litryn_content_move_marker(const litryn_edit_index *source,
                                              litryn_text_paragraph *p)
{
    litryn_authored_origin *o = &p->marker_origin;
    return !(p->record->transient || p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY) ||
           o->source_entry != 0 ||
           litryn_edit_index_side(source, o->start, &o->start) != LITRYN_EDIT_INSIDE;
}

#endif
