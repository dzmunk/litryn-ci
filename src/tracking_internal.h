#ifndef LITRYN_TRACKING_INTERNAL_H
#define LITRYN_TRACKING_INTERNAL_H
#include "tracking.h"
/* Tracking and optimizer only. Temporary results borrow supplied views through
 * destruction; they are never published as children of a persistent result. */
litryn_result litryn_tracking_build_view(litryn_allocator, const litryn_tracking_request *,
                                         const litryn_line_compose_view *,
                                         const litryn_justification_view *,
                                         const litryn_font_expansion_view *,
                                         litryn_tracking_report *);
/* Line `li`'s tracking capacity, as the full build totals it (total_stretch, total_shrink), with
 * nothing allocated and no opportunity kept: what a line search needs of a candidate line.
 * `out` takes the outcome and work; an invalid capacity is LITRYN_TRACKING_INVALID_POLICY. */
litryn_result litryn_tracking_line_totals(const litryn_tracking_request *,
                                          const litryn_line_compose_view *,
                                          const litryn_justification_view *, size_t li,
                                          litryn_layout_unit *stretch, litryn_layout_unit *shrink,
                                          litryn_tracking_report *out);
bool litryn_tracking_capacity_valid(litryn_tracking_capacity);
#endif
