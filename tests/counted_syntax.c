/* src/syntax.c, every read of a syntax record counted (counted_reads.h). */
#include "counted_reads.h"
#include "syntax_internal.h"

counted_reads test_reads;

#define litryn_blocks_get(blocks, index) (++test_reads.syntax, litryn_blocks_get((blocks), (index)))
#define litryn_blocks_cursor_get(cursor) (++test_reads.syntax, litryn_blocks_cursor_get(cursor))
#define litryn_blocks_place_of(blocks, metric, unit, out) \
    (++test_reads.syntax, litryn_blocks_place_of((blocks), (metric), (unit), (out)))
#include "../src/syntax.c"
