#include "record_columns.h"

/* The least and the greatest of what is left of a column's values by one step, about its first. */
typedef struct rest
{
    litryn_i64 least, most;
} rest;

/* A difference modulo 2^32, the nearer way round. */
static litryn_i64 apart(litryn_u32 a, litryn_u32 b)
{
    const litryn_u32 d = a - b;
    return d <= INT32_MAX ? (litryn_i64)d : (litryn_i64)d - (litryn_i64)UINT32_MAX - 1;
}

static void widen(rest *r, litryn_i64 value)
{
    r->least = value < r->least ? value : r->least;
    r->most = value > r->most ? value : r->most;
}

static unsigned width(const rest *r)
{
    const litryn_i64 span = r->most - r->least;
    return !span ? 0 : span <= UINT8_MAX ? 1 : span <= UINT16_MAX ? 2 : 4;
}

litryn_column litryn_column_fit(const unsigned char *bytes, const litryn_column *from, size_t first,
                                size_t count, size_t *size)
{
    *size = 0;
    if (!count)
    {
        return (litryn_column){0};
    }
    const litryn_u32 start = litryn_column_at(bytes, from, first);
    size_t same = 1; /* How many begin with the first's value: mostly all. */
    while (same < count && litryn_column_at(bytes, from, first + same) == start)
    {
        ++same;
    }
    if (same == count)
    {
        return (litryn_column){.base = start};
    }
    /* Counting on as evenly as from its first to its last, or not at all. */
    const litryn_i64 even =
        apart(litryn_column_at(bytes, from, first + count - 1), start) / (litryn_i64)(count - 1);
    const short step = even >= SHRT_MIN && even <= SHRT_MAX ? (short)even : 0;
    rest still = {0, 0};
    rest on = {0, 0};
    widen(&on, apart(0, (litryn_u32)step * (litryn_u32)(same - 1)));
    for (size_t i = same; i < count; ++i)
    {
        const litryn_u32 value = litryn_column_at(bytes, from, first + i);
        widen(&still, apart(value, start));
        widen(&on, apart(value, start + (litryn_u32)step * (litryn_u32)i));
    }
    const bool steps = width(&on) < width(&still);
    const rest *const r = steps ? &on : &still;
    const unsigned w = width(r);
    *size = w * count;
    return (litryn_column){.base = start + (litryn_u32)r->least,
                           .mask = w == 4 ? UINT32_MAX : (UINT32_C(1) << 8 * w) - 1,
                           .step = steps ? step : 0,
                           .stride = (unsigned short)w};
}

void litryn_column_write(unsigned char *out, const litryn_column *c, const unsigned char *bytes,
                         const litryn_column *from, size_t first, size_t count)
{
    unsigned char *at = out + c->at;
    for (size_t i = 0; c->stride && i < count; ++i, at += c->stride)
    {
        const litryn_u32 left = litryn_column_at(bytes, from, first + i) - c->base -
                                (litryn_u32)c->step * (litryn_u32)i;
        if (c->stride == 1)
        {
            *at = (unsigned char)left;
        }
        else if (c->stride == 2)
        {
            const unsigned short narrow = (unsigned short)left;
            memcpy(at, &narrow, sizeof(narrow));
        }
        else
        {
            memcpy(at, &left, sizeof(left));
        }
    }
}
