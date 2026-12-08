#ifndef LITRYN_CLOSE_NAME_H
#define LITRYN_CLOSE_NAME_H
#include <stdbool.h>
#include <stddef.h>

/* The current name closest to one written that names nothing (LANGUAGE "Problems and their
 * stand-ins"), as `litryn compile` and the editor's Problems suggest it: at most one edit away for
 * a name of four letters or fewer, two for a longer one, letter case aside, where an edit inserts,
 * deletes or substitutes a byte or swaps two neighbours. The nearest wins, then the nearest in
 * case, then the first in byte order. Names past LITRYN_CLOSE_NAME_BYTES are never close. */
#define LITRYN_CLOSE_NAME_BYTES 64u

typedef struct litryn_close_name
{
    const unsigned char *written;
    size_t length;
    const char *found; /* The closest name offered so far; NULL while none is close. */
    size_t found_length, distance, exact;
    bool same; /* A name offered is the one written: no name is close to it. */
} litryn_close_name;

void litryn_close_name_start(litryn_close_name *, const unsigned char *written, size_t length);
/* Offers one current name, name[0 .. length), which the search keeps while it is the closest. */
void litryn_close_name_offer(litryn_close_name *, const char *name, size_t length);
/* The closest name offered, or NULL when none is close or one is the name written. */
const char *litryn_close_name_found(const litryn_close_name *, size_t *length);
#endif
