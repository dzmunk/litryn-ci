#ifndef LITRYN_TYPESETTING_PAIRS_H
#define LITRYN_TYPESETTING_PAIRS_H
#include "litryn/allocator.h"
#include <stdint.h>

/* Samples are cheap rejection keys, never proof. Equal inputs must have equal
 * samples. Only a nonzero proof from an exact comparison admits a pair. */
typedef struct litryn_typesetting_comparison
{
    uint32_t before, after;
    unsigned char proof;
} litryn_typesetting_comparison;

/* Paragraphs between the longest common ends. If both sides have paragraphs,
 * their first pair and last pair are already known to differ. A comparison returns zero for
 * different shaping inputs, or the proof of equality to send to keep. Emit only equal pairs, in
 * strictly increasing order in both numberings. */
typedef struct litryn_typesetting_pairs
{
    void *user;
    size_t before, after;
    litryn_result (*compare)(void *, size_t old, size_t now, litryn_typesetting_comparison *out);
    litryn_result (*keep)(void *, size_t old, size_t now, unsigned char proof);
} litryn_typesetting_pairs;

litryn_result litryn_typesetting_pair_runs(const litryn_typesetting_pairs *, litryn_allocator);
#endif
