#ifndef LITRYN_TYPESETTING_MARKS_H
#define LITRYN_TYPESETTING_MARKS_H
#include "blocks.h"
#include "edit_map.h"
#include "text_itemize.h"

/* What one paragraph was shaped from (litryn_typesetting_request.retain): its signature, but for
 * what of it its text chunk stands for. The results that keep the paragraph hold it together, so
 * nothing writes it once one of them does. */
typedef struct litryn_shape_mark
{
    litryn_allocator allocator;
    size_t references;
    size_t length; /* Of its signature's bytes. */
    /* How many of them are its chunk part (sign_records): none when its chunk is keepable. */
    size_t records;
    /* How many after those are its identity part (sign_identity), which equal signatures need not
     * share; none unless `simple`. */
    size_t identity;
    /* Signed from its chunk, its place, its contexts and its plan inputs alone: with its chunk
     * held and no drop cap, inline object or first-line style, so that within one store its
     * identity part and plan inputs being the same make its signature the same (same_identity). */
    bool simple;
    litryn_u64 epoch; /* Addresses in identity are valid only in this record pool. */
    /* Its chunk, held while the mark is, so that a chunk compared by address (same_signature,
     * same_identity) is never another's; NULL where the mark may not hold it (holdable). When
     * keepable its chunk part is not among the bytes but read from the chunk again when asked
     * (records_of). Where the paragraph lies in it. */
    const litryn_text_chunk *chunk;
    bool keepable;
    size_t chunk_logical, chunk_item, logical_length, item_count;
    /* A first-line paragraph's form byte (sign_first_line), SIZE_MAX for none: zero as signed,
     * one once shaped as a probe, so that a later call never keeps the probe. */
    size_t form;
    unsigned char bytes[];
} litryn_shape_mark;

/* A paragraph signed while whether it is kept is not yet known (same_pair): where it now is,
 * SIZE_MAX for none, and its mark. */
typedef struct litryn_shape_probe
{
    size_t at;
    litryn_shape_mark *mark;
} litryn_shape_probe;

/* A mark of what `facts` says with these bytes, holding its chunk: the caller's one reference. */
litryn_result litryn_shape_mark_make(litryn_allocator, const litryn_shape_mark *facts,
                                     const litryn_vector *bytes, litryn_shape_mark **out);
void litryn_shape_mark_drop(litryn_shape_mark *);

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
