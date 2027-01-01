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

/* Record i of kind as shaping keeps it (numbered from the first of the paragraph it was shaped
 * with), one number for each of its fields; how many it has. */
static inline size_t shaping_fields(const litryn_typesetting_view *v, unsigned kind, size_t i,
                                    litryn_u32 fields[10])
{
    static const unsigned first[LITRYN_TYPESETTING_KINDS + 1] = {
        LITRYN_SCALAR_VALUE, LITRYN_GRAPHEME_FACE, LITRYN_GLYPH_ID, LITRYN_CLUSTER_RUN,
        LITRYN_TYPESETTING_FIELDS};
    litryn_typesetting_reader r = litryn_typesetting_read(v, kind);
    const litryn_typesetting_piece *p = litryn_typesetting_reader_piece(&r, i);
    const size_t count = first[kind + 1] - first[kind];
    for (size_t f = 0; f < count; ++f)
    {
        fields[f] =
            litryn_column_at(p->bytes[kind], &p->columns[first[kind] + f], i - p->first[kind]);
    }
    return count;
}

/* The fields of every record of kind, copied to out (room bytes); their size, or SIZE_MAX when
 * they do not fit. */
static inline size_t shaping_copy(const litryn_typesetting_view *v, unsigned kind, void *out,
                                  size_t room)
{
    size_t used = 0;
    for (size_t i = 0; i < shaping_count(v, kind); ++i)
    {
        litryn_u32 fields[10];
        const size_t bytes = shaping_fields(v, kind, i, fields) * sizeof(*fields);
        if (bytes > room - used)
        {
            return SIZE_MAX;
        }
        memcpy((unsigned char *)out + used, fields, bytes);
        used += bytes;
    }
    return used;
}

/* Whether the records of kind are those copied to `copy` (shaping_copy's `used` bytes). */
static inline bool shaping_same(const litryn_typesetting_view *v, unsigned kind, const void *copy,
                                size_t used)
{
    size_t from = 0;
    for (size_t i = 0; i < shaping_count(v, kind); ++i)
    {
        litryn_u32 fields[10];
        const size_t bytes = shaping_fields(v, kind, i, fields) * sizeof(*fields);
        if (bytes > used - from || memcmp((const unsigned char *)copy + from, fields, bytes))
        {
            return false;
        }
        from += bytes;
    }
    return from == used;
}
#endif
