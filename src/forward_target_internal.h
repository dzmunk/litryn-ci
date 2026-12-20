#ifndef LITRYN_FORWARD_TARGET_INTERNAL_H
#define LITRYN_FORWARD_TARGET_INTERNAL_H

#include "forward_targets.h"

/* Evidence shared by capture and planning. */
litryn_result litryn_forward_association(const litryn_evaluated_snapshot *v,
                                         const litryn_source *source,
                                         const litryn_authored_result *authored);
litryn_result litryn_forward_block_content(const litryn_source *source,
                                           const litryn_authored_result *a,
                                           litryn_authored_handle content,
                                           litryn_authored_origin marker,
                                           litryn_authored_handle *out);
litryn_authored_text_edit_request
litryn_forward_edit_request(const litryn_evaluated_snapshot *v, const litryn_source *source,
                            const litryn_syntax_tree *syntax,
                            const litryn_authored_result *authored, litryn_authored_handle text);
bool litryn_forward_realized_object(const void *object, litryn_authored_handle construct);

#endif
