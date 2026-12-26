#ifndef LITRYN_FORWARD_RANGE_H
#define LITRYN_FORWARD_RANGE_H
#include "editor_range.h"
#include "forward_targets.h"
/* Editing-layer coordinator. Endpoint IDs are normalized by private source order. */
litryn_result
litryn_forward_range_plan(litryn_allocator, const litryn_forward_targets *,
                          const litryn_evaluated_view *, const litryn_source *,
                          const litryn_syntax_tree *, const litryn_authored_result *, size_t first,
                          size_t last, litryn_authored_edit_selection, const void *, size_t,
                          litryn_forward_limits, litryn_authored_text_edit_plan **,
                          litryn_authored_edit_disposition *, litryn_authored_edit_capability *,
                          litryn_authored_edit_measurement *, litryn_editor_range_measurement *);
#endif
