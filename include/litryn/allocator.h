#ifndef LITRYN_ALLOCATOR_H
#define LITRYN_ALLOCATOR_H

#include <stdbool.h>
#include <stddef.h>

#include "litryn/result.h"

/* Callbacks allocate uninitialized storage or return NULL on failure. Alignment
 * is a power of two, at most _Alignof(max_align_t). Release receives the original
 * size/alignment. Both callbacks are required; user may be NULL. The caller owns
 * user and must keep it alive through the last release. No callback may reenter
 * or mutate the container making the call. */
typedef void *(*litryn_allocate_fn)(void *user, size_t size, size_t alignment);
typedef void (*litryn_deallocate_fn)(void *user, void *memory, size_t size, size_t alignment);

typedef struct litryn_allocator
{
    void *user;
    litryn_allocate_fn allocate;
    litryn_deallocate_fn deallocate;
} litryn_allocator;

bool litryn_alignment_is_supported(size_t alignment);
bool litryn_allocator_is_valid(litryn_allocator allocator);
/* Whether what one of them allocated the other can release. */
bool litryn_allocator_same(litryn_allocator a, litryn_allocator b);

/* size must be positive. On failure, *out_memory is unchanged. The output
 * pointer must not reside in storage affected by the operation. */
litryn_result litryn_allocate(litryn_allocator allocator, size_t size, size_t alignment,
                              void **out_memory);

/* NULL memory is a no-op. Otherwise all arguments must match a live allocation
 * from this allocator; the allocator must still be valid. */
void litryn_deallocate(litryn_allocator allocator, void *memory, size_t size, size_t alignment);

/* Explicit opt-in to the C runtime allocator. No implicit fallback exists. */
litryn_allocator litryn_allocator_system(void);

#endif
