#ifndef LITRYN_AUTHORED_ORIGIN_H
#define LITRYN_AUTHORED_ORIGIN_H

#include "litryn/authored.h"

/* A position and its role, including which occurrence supplied it. */
static inline bool litryn_authored_origin_same(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.source_entry == b.source_entry && a.start == b.start && a.length == b.length &&
           a.role == b.role && a.occurrence == b.occurrence;
}

/* Whether every byte of `inner` is one of `outer`'s. */
static inline bool litryn_authored_origin_holds(litryn_authored_origin outer,
                                                litryn_authored_origin inner)
{
    return outer.start != SIZE_MAX && outer.source_entry == inner.source_entry &&
           outer.start <= inner.start && inner.start - outer.start <= outer.length &&
           inner.length <= outer.length - (inner.start - outer.start);
}

/* Only an origin in this source moves with an edit. */
static inline bool litryn_authored_origin_local(litryn_authored_origin o)
{
    return !o.source_entry && o.start != SIZE_MAX &&
           !litryn_authored_origin_same(o, (litryn_authored_origin){0});
}

#endif
