#ifndef LITRYN_TAB_ALIGN_H
#define LITRYN_TAB_ALIGN_H

#include <stdbool.h>
#include <stdint.h>

/* Tab stops (LANGUAGE_12 §4), a leaf shared by the graph, typesetting and the composers. */
#define LITRYN_TAB_STOP_COUNT 12u

/* Where the text after a tab goes at its stop: starting, ending, centred, or with its first full
 * stop there. */
enum
{
    LITRYN_TAB_ALIGN_START = 0,
    LITRYN_TAB_ALIGN_END = 1,
    LITRYN_TAB_ALIGN_CENTER = 2,
    LITRYN_TAB_ALIGN_DECIMAL = 3 /* Its first full stop at the stop; else as END. */
};

/* A stop's leader, the text repeated across the gap its tab opens: one to this many UTF-8 bytes,
 * none of them a control character, so no NUL; NUL-padded, all NUL for none. */
#define LITRYN_TAB_LEADER_BYTES 8u

/* A tab's stops from its line's content start, exact absolute lengths in inches as
 * numerator/denominator: the explicit ones, increasing, then every `size` (zero: four of the
 * tab's own spaces). */
typedef struct litryn_tab_stops
{
    uint64_t size_numerator, size_denominator;
    uint64_t at_numerator[LITRYN_TAB_STOP_COUNT], at_denominator[LITRYN_TAB_STOP_COUNT];
    unsigned char align[LITRYN_TAB_STOP_COUNT];
    bool end[LITRYN_TAB_STOP_COUNT]; /* `at: end`: the line's measure, always last. */
    char leader[LITRYN_TAB_STOP_COUNT][LITRYN_TAB_LEADER_BYTES];
    unsigned count;
} litryn_tab_stops;

/* At most this many numbers describe a tab's stops (litryn_tab_stops_words). */
#define LITRYN_TAB_STOP_WORDS (3u + 4u * LITRYN_TAB_STOP_COUNT)

/* Stops as numbers for a key: equal stops, leaders included, give equal numbers and unequal ones
 * unequal numbers. Returns how many of out it wrote. */
static inline unsigned litryn_tab_stops_words(const litryn_tab_stops *s,
                                              uint64_t out[LITRYN_TAB_STOP_WORDS])
{
    const unsigned count = s->count < LITRYN_TAB_STOP_COUNT ? s->count : LITRYN_TAB_STOP_COUNT;
    unsigned n = 0;
    out[n++] = s->size_numerator;
    out[n++] = s->size_denominator;
    out[n++] = count;
    for (unsigned i = 0; i < count; ++i)
    {
        uint64_t leader = 0;
        for (unsigned k = LITRYN_TAB_LEADER_BYTES; k-- > 0;)
        {
            leader = leader << 8 | (unsigned char)s->leader[i][k];
        }
        out[n++] = s->at_numerator[i];
        out[n++] = s->at_denominator[i];
        out[n++] = (uint64_t)s->align[i] << 1 | (uint64_t)s->end[i];
        out[n++] = leader;
    }
    return n;
}

#endif
