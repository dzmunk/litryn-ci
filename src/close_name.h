#ifndef LITRYN_CLOSE_NAME_H
#define LITRYN_CLOSE_NAME_H
#include "litryn/allocator.h"
#include "litryn/result.h"
#include <stdbool.h>
#include <stddef.h>

/* The current name closest to one written that names nothing (LANGUAGE "Problems and their
 * stand-ins"), as `litryn compile` and the editor's Problems suggest it: at most one edit away for
 * a name of four letters or fewer, two for a longer one, letter case aside, where an edit inserts,
 * deletes or substitutes a byte or swaps two neighbours. The nearest wins, then the nearest in
 * case, then the first in byte order. Names of any length are compared. */

/* The written names whose edit table needs no allocation: the common case. */
#define LITRYN_CLOSE_NAME_INLINE 64u

typedef struct litryn_close_name
{
    const unsigned char *written;
    size_t length;
    const char *found; /* The closest name offered so far; NULL while none is close. */
    size_t found_length, distance, exact;
    bool same; /* A name offered is the one written: no name is close to it. */
    /* The edit table's three rows, each of length + 3: `inline_rows` for a name of up to
     * LITRYN_CLOSE_NAME_INLINE bytes, else the allocator's. A search points into itself: it is
     * never copied, and ends with litryn_close_name_finish. */
    litryn_allocator allocator;
    size_t *rows;
    size_t inline_rows[3 * (LITRYN_CLOSE_NAME_INLINE + 3)];
} litryn_close_name;

/* Begins a search for `written`. A name past LITRYN_CLOSE_NAME_INLINE bytes takes its table from
 * `allocator` (OUT_OF_MEMORY when it cannot, leaving a search that offers nothing close); a
 * shorter one never allocates, and `allocator` may then be zero. */
litryn_result litryn_close_name_start(litryn_close_name *, litryn_allocator allocator,
                                      const unsigned char *written, size_t length);
/* Offers one current name, name[0 .. length), which the search keeps while it is the closest. */
void litryn_close_name_offer(litryn_close_name *, const char *name, size_t length);
/* The closest name offered, or NULL when none is close or one is the name written. */
const char *litryn_close_name_found(const litryn_close_name *, size_t *length);
/* Releases the search's table; idempotent. */
void litryn_close_name_finish(litryn_close_name *);
#endif
