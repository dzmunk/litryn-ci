#ifndef LITRYN_TEST_COUNTED_READS_H
#define LITRYN_TEST_COUNTED_READS_H
#include <stddef.h>

/* What has been read of a document's records. A test linked with counted_syntax.c,
 * counted_authored.c and counted_native_edit.c takes those three instead of the library's own
 * files, whose code they are, with every read of a record counted. */
typedef struct counted_reads
{
    size_t syntax;   /* Records of the syntax tree. */
    size_t authored; /* Records of the authored result: a node, a child, an option, an origin. */
    size_t cells;    /* Cells of the caret geometry, each with its two stops. */
} counted_reads;

extern counted_reads test_reads;

#endif
