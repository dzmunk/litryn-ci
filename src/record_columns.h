#ifndef LITRYN_RECORD_COLUMNS_H
#define LITRYN_RECORD_COLUMNS_H
#include "litryn/types.h"
#include <stdbool.h>
#include <string.h>

/* Records read by field, each field a column: record i's is base + step * i + what stands at
 * `at` + stride * i of some bytes, under `mask`, all modulo 2^32. Most fields of text are the same
 * in every record of a row or count on evenly, and then no byte stands for them; most others differ
 * by less than 256. An array of structures is read in the same way, its stride a structure's size.
 *
 * A read takes four bytes: four can be read from every record's place. */
typedef struct litryn_column
{
    litryn_u32 at, base, mask;
    short step;
    unsigned short stride;
} litryn_column;

/* A field of a structure, of one, two or four bytes, as a column of an array of them. */
#define LITRYN_COLUMN_OF(type, field) \
    {.at = offsetof(type, field), \
     .mask = sizeof(((type *)0)->field) == 1   ? UINT32_C(0xff) \
             : sizeof(((type *)0)->field) == 2 ? UINT32_C(0xffff) \
                                               : UINT32_MAX, \
     .stride = sizeof(type)}

static inline litryn_u32 litryn_column_at(const unsigned char *bytes, const litryn_column *c,
                                          size_t i)
{
    litryn_u32 x;
    memcpy(&x, bytes + c->at + i * c->stride, sizeof(x));
    /* A narrow number stands at the place's first bytes: the lowest, or here the highest. */
    const unsigned short one = 1;
    unsigned char low;
    memcpy(&low, &one, 1);
    if (!low)
    {
        x >>= c->mask == 0xffu ? 24 : c->mask == 0xffffu ? 16 : 0;
    }
    return c->base + (litryn_u32)c->step * (litryn_u32)i + (x & c->mask);
}

/* The column that holds what `count` records from `first` on have in `from`, with the fewest bytes
 * it can, *size of them, which stand from 0 on until it is written. */
litryn_column litryn_column_fit(const unsigned char *bytes, const litryn_column *from, size_t first,
                                size_t count, size_t *size);
/* Writes a fitted column's bytes at its place in `out`. */
void litryn_column_write(unsigned char *out, const litryn_column *c, const unsigned char *bytes,
                         const litryn_column *from, size_t first, size_t count);

#endif
