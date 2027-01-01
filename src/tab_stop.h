#ifndef LITRYN_TAB_STOP_H
#define LITRYN_TAB_STOP_H

#include "layout_unit.h"
#include "tab_align.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* An exact absolute length in layout units; false when it does not convert. */
static inline bool litryn_tab_length(uint64_t numerator, uint64_t denominator,
                                     litryn_layout_unit *out)
{
    const litryn_quantity_length length = {
        .absolute = {numerator, denominator ? denominator : 1, false}, .em = {0, 1, false}};
    return litryn_layout_from_length(length, out) == LITRYN_OK;
}

/* The first stop past pen, its alignment and which explicit stop it is: an explicit one (`at: end`
 * is the line's measure), else the next multiple of the interval, start-aligned, numbered
 * SIZE_MAX; pen itself when there is no interval. False on overflow. */
static inline bool litryn_tab_stop_next(const litryn_tab_stops *stops, litryn_layout_unit space,
                                        litryn_layout_unit measure, litryn_layout_unit pen,
                                        bool right_to_left, litryn_layout_unit *out,
                                        unsigned *align, size_t *index)
{
    *align = LITRYN_TAB_ALIGN_START;
    *index = SIZE_MAX;
    for (size_t i = 0; i < stops->count; ++i)
    {
        const litryn_tab_stop *t = &stops->stop[i];
        litryn_layout_unit at = measure;
        if (!t->end && !litryn_tab_length(t->at_numerator, t->at_denominator, &at))
        {
            return false;
        }
        /* An end stop with a share: that share of the measure (an equation's centre, half). */
        if (t->end && t->at_numerator &&
            (!t->at_denominator || t->at_numerator > t->at_denominator ||
             litryn_layout_scale_ratio(measure, t->at_numerator, t->at_denominator, &at) !=
                 LITRYN_OK))
        {
            return false;
        }
        if (at > pen)
        {
            *out = at;
            *align = t->align < LITRYN_TAB_ALIGN_LEFT                       ? t->align
                     : (t->align == LITRYN_TAB_ALIGN_LEFT) != right_to_left ? LITRYN_TAB_ALIGN_START
                                                                            : LITRYN_TAB_ALIGN_END;
            *index = i;
            return true;
        }
    }
    litryn_layout_unit interval = 0;
    if (stops->size_numerator &&
        !litryn_tab_length(stops->size_numerator, stops->size_denominator, &interval))
    {
        return false;
    }
    if (!interval)
    {
        if (space < 0 || space > INT64_MAX / 4)
        {
            return false;
        }
        interval = 4 * space;
    }
    if (interval <= 0 || pen < 0)
    {
        *out = pen;
        return true;
    }
    const litryn_layout_unit steps = pen / interval + 1;
    if (steps > INT64_MAX / interval)
    {
        return false;
    }
    *out = steps * interval;
    return true;
}

/* A tab's advance from pen to its stop: the text after it, `following` wide up to the next tab or
 * the line's end (to its first full stop for a decimal one), starts at a start stop, ends at an
 * end or decimal stop, is centred on a centre one; never less than nothing. */
static inline litryn_layout_unit litryn_tab_advance(litryn_layout_unit pen, litryn_layout_unit stop,
                                                    unsigned align, litryn_layout_unit following)
{
    litryn_layout_unit target = stop;
    if (align == LITRYN_TAB_ALIGN_END || align == LITRYN_TAB_ALIGN_DECIMAL)
    {
        target = stop - following;
    }
    else if (align == LITRYN_TAB_ALIGN_CENTER)
    {
        target = stop - following / 2;
    }
    return target > pen ? target - pen : 0;
}

#endif
