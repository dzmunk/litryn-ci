#ifndef LITRYN_ARENA_H
#define LITRYN_ARENA_H

#include "litryn/allocator.h"

/* Borrowed, fixed-capacity backing. Fields are readable but caller-read-only.
 * This object must not be copied while in use or overlap its backing memory. */
typedef struct litryn_arena
{
    unsigned char *data;
    size_t capacity;
    size_t used;
} litryn_arena;

/* memory must be aligned to _Alignof(max_align_t), even for a smaller capacity.
 * NULL is accepted only for zero capacity. The caller owns the backing memory;
 * it outlives the arena and every allocation. Failure leaves *arena unchanged.
 * For typed objects, use backing without a declared type (e.g. allocator memory);
 * a declared character array is suitable for byte storage, not arbitrary typed
 * objects under C's effective-type rules. */
litryn_result litryn_arena_init(litryn_arena *arena, void *memory, size_t capacity);

/* size must be positive. Failure changes neither the arena nor *out_memory.
 * out_memory must not overlap the arena or its backing memory. */
litryn_result litryn_arena_allocate(litryn_arena *arena, size_t size, size_t alignment,
                                    void **out_memory);

/* Invalidates all allocations; retains backing, does not zero it. No live
 * containers may still use these allocations. NULL is a no-op. */
void litryn_arena_reset(litryn_arena *arena);

/* Borrows the arena at its stable address. Release is a no-op: growth of a
 * vector using this allocator retains its old buffers until arena reset.
 * Returned callbacks require an initialized arena. */
litryn_allocator litryn_arena_allocator(litryn_arena *arena);

#endif
