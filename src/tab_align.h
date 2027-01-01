#ifndef LITRYN_TAB_ALIGN_H
#define LITRYN_TAB_ALIGN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Tab stops (LANGUAGE §4), a leaf shared by the graph, typesetting and the composers. */

/* Where the text after a tab goes at its stop: starting, ending, centred, or with its first full
 * stop there. */
enum
{
    LITRYN_TAB_ALIGN_START = 0,
    LITRYN_TAB_ALIGN_END = 1,
    LITRYN_TAB_ALIGN_CENTER = 2,
    LITRYN_TAB_ALIGN_DECIMAL = 3, /* Its first full stop at the stop; else as END. */
    LITRYN_TAB_ALIGN_LEFT = 4,    /* Its left or right side there: its start or its end, by its */
    LITRYN_TAB_ALIGN_RIGHT = 5    /* paragraph's direction. */
};

/* One explicit stop: from its line's content start, an exact absolute length in inches as
 * numerator/denominator, or with `end` the line's measure (with a length, that share of it: an
 * equation's centre); its alignment; and its leader, the text repeated across the gap its tab
 * opens, `leader_length` bytes of its list's text from `leader`, none of them a control character
 * (no leader for none). */
typedef struct litryn_tab_stop
{
    uint64_t at_numerator, at_denominator;
    size_t leader, leader_length;
    unsigned char align;
    bool end; /* `at: end`, always last. */
} litryn_tab_stop;

/* A tab's stops as read: the explicit ones, increasing, then every `size` (zero: four of the tab's
 * own spaces); `text` holds their leaders. */
typedef struct litryn_tab_stops
{
    uint64_t size_numerator, size_denominator;
    const litryn_tab_stop *stop;
    size_t count;
    const unsigned char *text;
} litryn_tab_stops;

/* A tab's stops as a record holds them: its paragraph's `tab-size`, and the handle of its explicit
 * stops in a table (tab_table.h) its holder names. */
typedef struct litryn_tab_held
{
    uint64_t size_numerator, size_denominator;
    size_t list;
} litryn_tab_held;

/* Stops as numbers for a key, one at a time from a zeroed cursor: equal stops, leaders included,
 * give equal numbers and unequal ones unequal numbers. False after the last. */
typedef struct litryn_tab_words
{
    size_t next, stop, part;
} litryn_tab_words;

static inline bool litryn_tab_stops_word(const litryn_tab_stops *s, litryn_tab_words *w,
                                         uint64_t *out)
{
    if (w->next < 3)
    {
        const uint64_t head[3] = {s->size_numerator, s->size_denominator, s->count};
        *out = head[w->next++];
        return true;
    }
    if (w->stop >= s->count)
    {
        return false;
    }
    const litryn_tab_stop *t = &s->stop[w->stop];
    if (w->part < 4)
    {
        const uint64_t fixed[4] = {t->at_numerator, t->at_denominator,
                                   (uint64_t)t->align << 1 | (uint64_t)t->end, t->leader_length};
        *out = fixed[w->part];
    }
    else
    {
        /* Its leader, eight bytes a number. */
        const size_t from = (w->part - 4) * 8;
        uint64_t word = 0;
        for (size_t k = 8; k-- > 0;)
        {
            word = word << 8 | (from + k < t->leader_length ? s->text[t->leader + from + k] : 0u);
        }
        *out = word;
    }
    if (++w->part >= 4 + t->leader_length / 8 + (t->leader_length % 8 != 0))
    {
        w->part = 0;
        ++w->stop;
    }
    return true;
}

#endif
