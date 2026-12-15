#ifndef LITRYN_TEST_SHAPING_RECORDS_H
#define LITRYN_TEST_SHAPING_RECORDS_H
#include "typesetting.h"

#include <string.h>

/* Piece i's scalars, graphemes, glyphs or clusters (kind) as shaping keeps them: each paragraph's
 * in a chunk of its own, numbered from the paragraph's first. *bytes: their size. */
static inline const void *shaping_piece_records(const litryn_typesetting_view *v, size_t i,
                                                unsigned kind, size_t *bytes)
{
    const litryn_typesetting_piece *p = &v->pieces[i];
    const size_t count = litryn_typesetting_piece_end(v, p, kind) - p->first[kind];
    switch (kind)
    {
        case LITRYN_TYPESETTING_SCALARS:
            *bytes = count * sizeof(*p->scalars);
            return p->scalars;
        case LITRYN_TYPESETTING_GRAPHEMES:
            *bytes = count * sizeof(*p->graphemes);
            return p->graphemes;
        case LITRYN_TYPESETTING_GLYPHS:
            *bytes = count * sizeof(*p->glyphs);
            return p->glyphs;
        default:
            *bytes = count * sizeof(*p->clusters);
            return p->clusters;
    }
}

/* Every piece's records of kind, piece after piece, copied to out (room bytes); their size, or
 * SIZE_MAX when they do not fit. */
static inline size_t shaping_copy(const litryn_typesetting_view *v, unsigned kind, void *out,
                                  size_t room)
{
    size_t used = 0;
    for (size_t i = 0; i < v->piece_count; ++i)
    {
        size_t bytes;
        const void *records = shaping_piece_records(v, i, kind, &bytes);
        if (bytes > room - used)
        {
            return SIZE_MAX;
        }
        if (bytes)
        {
            memcpy((unsigned char *)out + used, records, bytes);
        }
        used += bytes;
    }
    return used;
}

/* Whether the records of kind are those copied to `copy` (shaping_copy's `used` bytes). */
static inline bool shaping_same(const litryn_typesetting_view *v, unsigned kind, const void *copy,
                                size_t used)
{
    size_t at = 0;
    for (size_t i = 0; i < v->piece_count; ++i)
    {
        size_t bytes;
        const void *records = shaping_piece_records(v, i, kind, &bytes);
        if (bytes > used - at ||
            (bytes && memcmp((const unsigned char *)copy + at, records, bytes)))
        {
            return false;
        }
        at += bytes;
    }
    return at == used;
}
#endif
