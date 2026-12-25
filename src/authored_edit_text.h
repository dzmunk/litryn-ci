#ifndef LITRYN_AUTHORED_EDIT_TEXT_H
#define LITRYN_AUTHORED_EDIT_TEXT_H

#include "authored_edit_private.h"

/* Source-aware mechanics borrow a validated Text context from one unchanged
 * source/syntax/result association. They acquire no context and publish nothing.
 * Byte/fragment/scalar loops stay in the implementation. Predicate/analysis
 * outputs are values: no destruction on refusal or failure. These prospective
 * boundary checks do not substitute the current Paragraph projection. */
bool litryn_edit_replacement_valid(const void *data, size_t length, bool *out_horizontal);

bool litryn_edit_selection_valid(const litryn_edit_text_context *context,
                                 litryn_authored_edit_selection selection);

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

struct litryn_authored_plan_edit;

/* litryn_edit_end_atoms for the bytes [from, *to) of `bytes`, the writable insert of edits[i]
 * (`count` edits of the source the revision and length name, ascending and disjoint), before what
 * the document holds after them once every edit applies: later edits' inserts, which must already
 * be final, and the source between them. The insert's later bytes move down with its length;
 * *to and *mark (a position in `bytes`, or NULL) move with them. */
litryn_result litryn_edit_end_planned_atoms(const litryn_source *source, litryn_u64 revision,
                                            size_t source_length,
                                            struct litryn_authored_plan_edit *edits, size_t count,
                                            size_t i, unsigned char *bytes, size_t from, size_t *to,
                                            size_t *mark,
                                            litryn_authored_edit_measurement *measurement);

/* The same for edits[i] whose insert is one atom ending with LITRYN_EDIT_NAME_END, held in
 * read-only bytes: its insert_length leaves the name end out where it is not needed. */
litryn_result litryn_edit_end_planned_atom(const litryn_source *source, litryn_u64 revision,
                                           size_t source_length,
                                           struct litryn_authored_plan_edit *edits, size_t count,
                                           size_t i, litryn_authored_edit_measurement *measurement);

litryn_result litryn_edit_validate_generated_command_boundary(
    const litryn_source *source, const litryn_syntax_tree *syntax, size_t owner_entry,
    size_t edit_end, const unsigned char *insert, size_t insert_length,
    litryn_authored_edit_measurement *measurement, litryn_authored_edit_capability *capability);

bool litryn_edit_selected_horizontal_source(const litryn_edit_text_context *context, size_t start,
                                            size_t end);

void litryn_edit_analyze_text_split(const litryn_edit_text_context *text,
                                    litryn_authored_edit_selection selection, size_t selected_index,
                                    size_t child_count, litryn_edit_split_analysis *analysis,
                                    litryn_authored_edit_capability *capability);

void litryn_edit_line_ending_bytes(litryn_authored_edit_line_ending ending,
                                   const unsigned char **bytes, size_t *length);

void litryn_edit_single_line_ending_bytes(litryn_authored_edit_line_ending ending,
                                          const unsigned char **bytes, size_t *length);

/* Acquires and destroys its own suffix Text context on every exit; returns only
 * a hazard value. Borrowed block must belong to request's current projection. */

/* Borrowed, ordered source join edits and current CST Paragraph bounds.
 * No allocation or source copy. Returns at most one complete literal dot origin
 * to escape, or SIZE_MAX. The caller owns payload staging and finalization. */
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

litryn_result litryn_edit_command_batch_check(const litryn_source *source,
                                              const litryn_syntax_tree *syntax,
                                              const struct litryn_authored_plan_edit *edits,
                                              size_t count, litryn_authored_edit_measurement *work,
                                              litryn_authored_edit_capability *capability);

litryn_result litryn_edit_join_inline_check(const litryn_source *source,
                                            const litryn_syntax_tree *syntax,
                                            const struct litryn_authored_plan_edit *edits,
                                            size_t count, litryn_authored_edit_measurement *work,
                                            litryn_authored_edit_capability *capability);
/* The literal-delimiter half of litryn_edit_join_inline_check alone: for a batch whose command
 * and comment seams the caller checked itself (a bare name it ended with `()`). */
litryn_result litryn_edit_join_delimiter_check(const litryn_source *source,
                                               const struct litryn_authored_plan_edit *edits,
                                               size_t count, litryn_authored_edit_measurement *work,
                                               litryn_authored_edit_capability *capability);

/* Request is nonnull; validates metadata and source association without copying. */
litryn_result litryn_edit_validate_text_request(const litryn_authored_text_edit_request *request);

#endif
