#ifndef LITRYN_HASH_SLOT_H
#define LITRYN_HASH_SLOT_H

#include <stddef.h>

#include "litryn/types.h"

/* The place a key starts at in an open-addressed table of `mask + 1` places, a power of two. The
 * multiplicative product is folded: its low half depends on the key's low half alone, so keys
 * differing above it (a locator's page above its slot in that page) would otherwise start at the
 * same few places. */
static inline size_t litryn_hash_slot(litryn_u64 key, size_t mask)
{
    const litryn_u64 x = key * UINT64_C(0x9e3779b97f4a7c15);
    return (size_t)(x ^ (x >> 32)) & mask;
}

#endif
