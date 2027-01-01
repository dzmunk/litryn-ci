#ifndef LITRYN_RECORD_ROOM_H
#define LITRYN_RECORD_ROOM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Room for `count` records of `size` bytes, aligned, after the `*total` bytes before, in a piece of
 * memory laid out before it is allocated: their place in it. *fits is false past what it can
 * hold. */
static inline size_t litryn_record_room(size_t *total, size_t count, size_t size, size_t align,
                                        bool *fits)
{
    const size_t at = (*total + align - 1) / align * align;
    *fits = *fits && at >= *total && (!count || size <= (SIZE_MAX - at) / count);
    *total = *fits ? at + count * size : *total;
    return at;
}
#endif
