#ifndef LITRYN_AUTHORED_EDIT_TEXT_H
#define LITRYN_AUTHORED_EDIT_TEXT_H

#include "authored_edit.h"

/* Check seams in increasing index order against the complete prospective batch.
 * Earlier checks own lookahead through later deleted envelopes. *terminate requests
 * LITRYN_EDIT_NAME_END at this exact seam, or, *dot, before the retained dot just before it: the
 * edit then starts one byte earlier and writes the name end and the dot before its own bytes
 * (`\\tab.` and a letter make `\\tab().x`). Body/gap captures refuse.
 * Callers own payload storage and must map selection/proofs after shielding. */
litryn_result litryn_edit_command_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const litryn_source_edit *edits, size_t count, size_t index,
                                       bool *terminate, bool *dot,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability);

/* Read-only guard for compound planners without a proved shielding/caret route: refuses a
 * changed `\\-` and a comment opener, except one that a single backslash shields (*shield), before
 * the retained hyphens it starts with, *before of them, which is refused where `before` is NULL. */
litryn_result litryn_edit_comment_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const litryn_source_edit *edits, size_t count, size_t index,
                                       bool *shield, size_t *before,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability);

#endif
