#ifndef LITRYN_SOURCE_H
#define LITRYN_SOURCE_H

#include "litryn/allocator.h"
#include "litryn/types.h"

/* An owning, opaque source object. No backing representation is part of the ABI.
 * All positions/lengths count bytes, including BOM, NUL and malformed UTF-8. */
typedef struct litryn_source litryn_source;

typedef struct litryn_source_edit
{
    size_t start;
    size_t delete_length;
    const void *insert;
    size_t insert_length;
} litryn_source_edit;

/* Copies bytes (NULL allowed iff length == 0). Initial revision is 1. The
 * allocator context remains borrowed until destruction; typed allocation must
 * be supported. Failure leaves *out_source unchanged. */
litryn_result litryn_source_create(litryn_allocator allocator, const void *bytes, size_t length,
                                   litryn_source **out_source);
/* NULL is a no-op. All borrowed spans become invalid. */
void litryn_source_destroy(litryn_source *source);

/* NULL returns zero; revision zero never identifies a live source. */
size_t litryn_source_length(const litryn_source *source);
litryn_u64 litryn_source_revision(const litryn_source *source);

/* Copies exactly length bytes, with no terminator. destination must hold length
 * writable bytes outside the source's allocations. NULL is allowed for zero
 * length. Invalid/stale requests leave destination unchanged. Copying [0, length)
 * of the whole source is the flatten/export operation. */
litryn_result litryn_source_copy(const litryn_source *source, litryn_u64 expected_revision,
                                 size_t start, size_t length, void *destination);

/* Receives nonempty spans in logical order; chunk boundaries are unspecified.
 * Returning an error stops traversal and propagates that result. Callback side
 * effects are not rolled back. It must not modify/destroy this source or its
 * bytes. Spans remain borrowed until the next byte-changing commit, successful
 * compaction, or destroy. They are not snapshots. A no-op or failed operation
 * preserves borrowed spans. */
typedef litryn_result (*litryn_source_visit_fn)(void *user, const unsigned char *bytes,
                                                size_t length);
litryn_result litryn_source_visit(const litryn_source *source, litryn_u64 expected_revision,
                                  size_t start, size_t length, litryn_source_visit_fn visitor,
                                  void *user);

/* All edits address expected_revision of THIS source. Start offsets must be
 * strictly increasing, and each start must be >= the previous deletion's end.
 * Adjacent edits are allowed; duplicate starts (even empty edits) are invalid.
 * Combine same-position insertions into one span before calling.
 *
 * edits may be NULL iff count == 0. insert may be NULL iff insert_length == 0.
 * Descriptors must be outside this source and remain unchanged during the call.
 * Insertion spans may alias one another or borrowed spans from this source;
 * they are copied before any backing changes. All caller spans must be valid.
 *
 * Entire-batch validation precedes mutation. On any error the committed bytes,
 * length, revision, and borrowed spans are unchanged. Allocator side effects
 * (e.g. arena consumption) are not rolled back. No callback may reenter or
 * observe this source during allocation/release. There is no synchronization.
 *
 * Byte-identical output, including an empty batch, succeeds without allocation
 * or revision change. Stale revisions/invalid batches still fail. Otherwise the
 * revision increments once; UINT64_MAX returns LIMIT instead of wrapping. A
 * revision is local to this source, not a persistent or collaboration identity. */
litryn_result litryn_source_apply(litryn_source *source, litryn_u64 expected_revision,
                                  const litryn_source_edit *edits, size_t count);

/* Rebuild the current logical bytes into one fresh immutable base backing, an
 * empty add backing, and a minimal private tree. This physical maintenance does
 * not change bytes, length, or revision and produces no source transition.
 * A stale revision or allocation failure has no effect. Already compact storage
 * succeeds without allocation. Successful compaction invalidates borrowed spans;
 * allocator callbacks must not reenter or observe this source. */
litryn_result litryn_source_compact(litryn_source *source, litryn_u64 expected_revision);

#endif
