#ifndef LITRYN_TEST_SHAPING_RECORDS_H
#define LITRYN_TEST_SHAPING_RECORDS_H
#include "typesetting.h"

#include <string.h>

static inline size_t shaping_count(const litryn_typesetting_view *v, unsigned kind)
{
    const size_t counts[LITRYN_TYPESETTING_KINDS] = {v->scalar_count, v->grapheme_count,
                                                     v->glyph_count, v->cluster_count};
    return counts[kind];
}

/* The scalars, graphemes, glyphs or clusters (kind) from the view's record `at` to the end of its
 * row, as shaping keeps them: numbered from the first of the paragraph they were shaped with.
 * *bytes: their size; *next: the record after them. */
static inline const void *shaping_row_records(const litryn_typesetting_view *v, unsigned kind,
                                              size_t at, size_t *next, size_t *bytes)
{
    litryn_typesetting_reader r = litryn_typesetting_read(v, kind);
    const litryn_typesetting_piece *p = litryn_typesetting_reader_piece(&r, at);
    const size_t count = p->end[kind] - at;
    const size_t first = at - p->first[kind]; /* The row's arrays start at its own first record. */
    *next = p->end[kind];
    switch (kind)
    {
        case LITRYN_TYPESETTING_SCALARS:
            *bytes = count * sizeof(*p->scalars);
            return p->scalars + first;
        case LITRYN_TYPESETTING_GRAPHEMES:
            *bytes = count * sizeof(*p->graphemes);
            return p->graphemes + first;
        case LITRYN_TYPESETTING_GLYPHS:
            *bytes = count * sizeof(*p->glyphs);
            return p->glyphs + first;
        default:
            *bytes = count * sizeof(*p->clusters);
            return p->clusters + first;
    }
}

/* Every row's records of kind, row after row, copied to out (room bytes); their size, or
 * SIZE_MAX when they do not fit. */
static inline size_t shaping_copy(const litryn_typesetting_view *v, unsigned kind, void *out,
                                  size_t room)
{
    size_t used = 0;
    for (size_t at = 0; at < shaping_count(v, kind);)
    {
        size_t bytes;
        const void *records = shaping_row_records(v, kind, at, &at, &bytes);
        if (bytes > room - used)
        {
            return SIZE_MAX;
        }
        memcpy((unsigned char *)out + used, records, bytes);
        used += bytes;
    }
    return used;
}

/* Whether the records of kind are those copied to `copy` (shaping_copy's `used` bytes). */
static inline bool shaping_same(const litryn_typesetting_view *v, unsigned kind, const void *copy,
                                size_t used)
{
    size_t from = 0;
    for (size_t at = 0; at < shaping_count(v, kind);)
    {
        size_t bytes;
        const void *records = shaping_row_records(v, kind, at, &at, &bytes);
        if (bytes > used - from || memcmp((const unsigned char *)copy + from, records, bytes))
        {
            return false;
        }
        from += bytes;
    }
    return from == used;
}
#endif
