/* src/native_edit.c, every read of a cell counted (counted_reads.h). */
#include "counted_reads.h"
#include "native_edit.h"
#include "native_edit_order.h"

#define litryn_native_edit_segment_cell(segment, index) \
    (++test_reads.cells, litryn_native_edit_segment_cell((segment), (index)))
#include "../src/native_edit.c"
