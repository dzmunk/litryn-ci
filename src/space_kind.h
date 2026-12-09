#ifndef LITRYN_SPACE_KIND_H
#define LITRYN_SPACE_KIND_H

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "litryn/types.h"

/* The scalar of `\space(kind)` (LANGUAGE_12 §4), or zero for a name that is not a kind. Each is
 * a fixed-width space: it never stretches like a word space. */
static inline litryn_u32 litryn_space_kind_scalar(const unsigned char *name, size_t length)
{
    static const struct
    {
        const char *name;
        litryn_u32 scalar;
    } kinds[] = {{"thin", 0x2009u},
                 {"hair", 0x200Au},
                 {"em", 0x2003u},
                 {"en", 0x2002u},
                 {"figure", 0x2007u}};

    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i)
    {
        if (strlen(kinds[i].name) == length && !memcmp(kinds[i].name, name, length))
        {
            return kinds[i].scalar;
        }
    }
    return 0;
}

/* Whether an explicit space's scalar is ' ', a tab (`\\tab`) or a kind's. */
static inline bool litryn_space_scalar_valid(litryn_u32 scalar)
{
    return scalar == ' ' || scalar == '\t' || scalar == 0x2009u || scalar == 0x200Au ||
           scalar == 0x2003u || scalar == 0x2002u || scalar == 0x2007u;
}

/* Bytes of an explicit space's scalar in UTF-8: 1 for ' ' and a tab, 3 for every kind. */
static inline size_t litryn_space_scalar_length(litryn_u32 scalar)
{
    return scalar == ' ' || scalar == '\t' ? 1u : 3u;
}

#endif
