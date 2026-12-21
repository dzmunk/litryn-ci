#ifndef LITRYN_TYPESETTING_MARKS_H
#define LITRYN_TYPESETTING_MARKS_H
#include "blocks.h"
#include "edit_map.h"
#include "text_itemize.h"

typedef struct litryn_shape_mark
{
    size_t start, end; /* Of its signature's bytes among its result's. */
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
} litryn_shape_mark;

/* A paragraph signed while whether it is kept is not yet known (same_pair): where it now is,
 * SIZE_MAX for none, and its mark. */
typedef struct litryn_shape_probe
{
    size_t at;
    litryn_shape_mark mark;
} litryn_shape_probe;

/* Only active slots hold chunks. An unused slot has a null chunk, and
 * its start links to the next hole (one-based, zero ends the list).
 * A shared range of the order holds slot numbers, never stale chunks. */
typedef struct litryn_shape_marks
{
    litryn_vector signatures, slots;
    litryn_blocks order;
    size_t free_slot, garbage;
} litryn_shape_marks;

typedef struct litryn_shape_patch
{
    litryn_blocks order;
    litryn_vector compact;
    size_t free_slot, length, garbage;
} litryn_shape_patch;

const litryn_shape_mark *litryn_shape_mark_at(const litryn_shape_marks *, size_t);
litryn_result litryn_shape_marks_seal(litryn_shape_marks *);
litryn_result litryn_shape_prepare_marks(litryn_shape_marks *, const litryn_shape_marks *,
                                         const litryn_vector *replaced, const litryn_vector *runs,
                                         litryn_shape_patch *);
void litryn_shape_apply_marks(litryn_shape_marks *, litryn_shape_marks *,
                              const litryn_vector *replaced, const litryn_vector *runs,
                              litryn_shape_patch *);
void litryn_shape_patch_destroy(litryn_shape_patch *);
void litryn_shape_marks_destroy(litryn_shape_marks *);
#endif
