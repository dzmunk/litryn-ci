#ifndef LITRYN_DEFLATE_H
#define LITRYN_DEFLATE_H

#include "litryn/allocator.h"
#include "litryn/result.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* zlib streams (RFC 1950) of deflate (RFC 1951), made in core with no dependency: the one
 * compressor, for every stream PDF output generates (OUTPUT, "PDF output size") and a
 * TIFF's preview PNG (raster_image.c).
 *
 * COMPRESS finds repeats with LZ77 over a 32 KiB window (a hash of three bytes, chains of at most
 * 128 candidates, one step of lazy matching) and codes each block of at most 16,384 symbols in
 * whichever of dynamic Huffman codes (optimal lengths of at most 15 bits, by package-merge), the
 * fixed codes or a stored block is smallest. STORE writes stored blocks of 65,535 bytes, the last
 * shorter. STORE needs no Huffman tables, chains or tokens. Either way what is made depends
 * only on the bytes written, never on how they are split into writes, the platform or the build.
 *
 * A state holds one fixed allocation (litryn_deflate_bytes) for its whole life and makes one
 * stream after another: `last` ends the stream, its Adler-32 included, and the next write begins
 * the next. Each write hands what it makes to `sink` as it is made; a failed write (the sink's
 * result) abandons its stream, so the next write begins a new one.
 *
 * A state is made for streams of at most `longest` bytes (SIZE_MAX: any) and holds memory in
 * proportion to that, up to the full state's (349 KB to compress; a stored state holds a
 * block's 64 KiB at most): a short stream's state holds its window, chains and map, not 32 KiB
 * of each. It makes exactly the bytes the full state would. litryn_deflate_longest is the longest
 * stream it takes, at least what it was made for; a write that would make a stream longer is
 * INVALID_ARGUMENT and abandons that stream. */

typedef litryn_result (*litryn_deflate_sink)(void *context, const unsigned char *bytes,
                                             size_t count);

typedef enum litryn_deflate_mode
{
    LITRYN_DEFLATE_COMPRESS,
    LITRYN_DEFLATE_STORE
} litryn_deflate_mode;

typedef struct litryn_deflate litryn_deflate;

/* The one allocation a state for streams of at most `longest` bytes takes. */
size_t litryn_deflate_bytes(litryn_deflate_mode, size_t longest);

litryn_result litryn_deflate_create(litryn_allocator, litryn_deflate_mode, size_t longest,
                                    litryn_deflate **);
/* The longest stream the state takes (SIZE_MAX: any). */
size_t litryn_deflate_longest(const litryn_deflate *);
litryn_result litryn_deflate_write(litryn_deflate *, const unsigned char *bytes, size_t count,
                                   bool last, litryn_deflate_sink, void *context);
/* Abandons the stream being written, if any: the next write begins a new one. */
void litryn_deflate_abandon(litryn_deflate *);
void litryn_deflate_destroy(litryn_deflate *);

/* Test hook: number a new state's positions from `position` (one at creation), so that the rebasing
 * a state does every four GiB it has read is reached quickly. What a state makes does not depend
 * on it. INVALID_ARGUMENT after the first write, or for zero. */
litryn_result litryn_deflate_test_position(litryn_deflate *, uint32_t position);

/* Test hook: give a COMPRESS block arbitrary symbol frequencies to check its length-limited
 * codes independently of matching. At least two symbols get a code in length[0, n).
 * INVALID_ARGUMENT for STORE, n outside 2 to 286, limit outside 2 to 15 or n above 2^limit. */
litryn_result litryn_deflate_test_lengths(litryn_deflate *, const uint32_t *frequency, unsigned n,
                                          unsigned limit, unsigned char *length);

#endif
