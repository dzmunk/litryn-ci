#ifndef LITRYN_GLYPH_ORIGINS_H
#define LITRYN_GLYPH_ORIGINS_H
#include "line_compose.h"

/* The run of its making (litryn_line_origin_run) that holds composition line `line`, whole: its
 * number (litryn_line_origin_run_id) and its lines [*first, *first + *count), one after another
 * whatever the pages do with them, a line continued past a break as many as it is parted in. Zero
 * where the line has no origin, not all of the run's lines are there in their order, or the first
 * `placed` lines, those that stand somewhere, end within it. */
litryn_u64 litryn_glyph_run_of(const litryn_line_compose_view *, size_t placed, size_t line,
                               size_t *first, size_t *count);
#endif
