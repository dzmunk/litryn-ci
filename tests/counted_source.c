/* src/source.c, every byte copied out of a document counted (counted_reads.h). */
#include "counted_reads.h"
#include "source_internal.h"

#include <string.h>

#define memcpy(to, from, length) (test_reads.source += (length), memcpy((to), (from), (length)))
#include "../src/source.c"
