#ifndef LITRYN_AUTHORED_EDIT_TEXT_H
#define LITRYN_AUTHORED_EDIT_TEXT_H

#include "authored_edit_private.h"

/* Source-aware mechanics borrow a validated Text context from one unchanged
 * source/syntax/result association. They acquire no context and publish nothing.
 * Byte/fragment/scalar loops stay in the implementation. Predicate/analysis
 * outputs are values: no destruction on refusal or failure. These prospective
 * boundary checks do not substitute the current Paragraph projection. */
bool litryn_edit_replacement_valid(const void *data, size_t length, bool *out_horizontal);

bool litryn_edit_encode_literal(unsigned char *destination, size_t *at, const unsigned char *bytes,
                                size_t length, bool left_horizontal, bool right_horizontal,
                                bool pipe);

/* Whether typed text holding a `|` lands directly in a \\row's body, where it would end a cell
 * (LANGUAGE §8): the encoder then writes `\\|` (pipe). Read from the text's checkpoint, and
 * only when the text holds one. */
litryn_result litryn_edit_pipe(const litryn_syntax_tree *syntax, size_t position, const void *text,
                               size_t length, bool *pipe, litryn_authored_edit_measurement *work);

/* litryn_edit_end_atoms for bytes written at `position` of the source the revision and length
 * name, before the source that follows them there. */
litryn_result litryn_edit_end_atoms_at(const litryn_source *source, litryn_u64 revision,
                                       size_t source_length, size_t position, unsigned char *bytes,
                                       size_t *length, size_t *mark,
                                       litryn_authored_edit_measurement *measurement);

void litryn_edit_single_line_ending_bytes(litryn_authored_edit_line_ending ending,
                                          const unsigned char **bytes, size_t *length);

struct litryn_authored_plan_edit;
/* Check seams in increasing index order against the complete prospective batch.
 * Earlier checks own lookahead through later deleted envelopes. *terminate requests
 * LITRYN_EDIT_NAME_END at this exact seam, or, *dot, before the retained dot just before it: the
 * edit then starts one byte earlier and writes the name end and the dot before its own bytes
 * (`\\tab.` and a letter make `\\tab().x`). Body/gap captures refuse.
 * Callers own payload storage and must map selection/proofs after shielding. */
litryn_result litryn_edit_command_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const struct litryn_authored_plan_edit *edits, size_t count,
                                       size_t index, bool *terminate, bool *dot,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability);

/* Read-only guard for compound planners without a proved shielding/caret route: refuses a
 * changed `\\-` and a comment opener, except one that a single backslash shields (*shield), before
 * the retained hyphens it starts with, *before of them, which is refused where `before` is NULL. */
litryn_result litryn_edit_comment_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const struct litryn_authored_plan_edit *edits, size_t count,
                                       size_t index, bool *shield, size_t *before,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability);

/* Request is nonnull; validates metadata and source association without copying. */
litryn_result litryn_edit_validate_text_request(const litryn_authored_text_edit_request *request);

#endif
