#ifndef LITRYN_FRAGMENT_MEASURE_H
#define LITRYN_FRAGMENT_MEASURE_H
#include "line_compose.h"

/* One measurement fragment, possibly subdivided by final bidi. Aggregate signed
 * design advances before nearest/ties-even scaling; retained is a cluster prefix.
 * No allocation or lower-result mutation. Outputs are atomic on error. */
typedef struct litryn_fragment_measurement
{
    int64_t design_advance, retained_design_advance;
    litryn_layout_unit advance, retained_advance;
    size_t glyphs_inspected;
} litryn_fragment_measurement;

/* Given both checked design sums, finish the width of the whole fragment and its retained
 * prefix. A tab or object takes its specified width and has no design advance. */
litryn_result litryn_fragment_scale(const litryn_line_compose_run *, size_t cluster_count,
                                    size_t retained_count, litryn_fragment_measurement *);

litryn_result litryn_fragment_measure(const litryn_line_compose_view *,
                                      const litryn_line_compose_run *, size_t first_cluster,
                                      size_t cluster_count, size_t retained_count,
                                      litryn_fragment_measurement *);
#endif
