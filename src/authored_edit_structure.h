#ifndef LITRYN_AUTHORED_EDIT_STRUCTURE_H
#define LITRYN_AUTHORED_EDIT_STRUCTURE_H

#include "authored_edit_private.h"

litryn_result
litryn_edit_position_marker(litryn_allocator, const litryn_authored_text_edit_request *, size_t,
                            litryn_authored_edit_measurement, litryn_authored_text_edit_plan **,
                            litryn_authored_edit_disposition *, litryn_authored_edit_capability *,
                            litryn_authored_edit_measurement *);
#endif
