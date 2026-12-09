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
bool litryn_tracking_capacity_valid(litryn_tracking_capacity);
#endif
