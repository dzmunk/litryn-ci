#ifndef LITRYN_AUTHORED_EDIT_TEXT_H
#define LITRYN_AUTHORED_EDIT_TEXT_H

#include "authored_edit_private.h"

/* Source-aware mechanics borrow a validated Text context from one unchanged
 * source/syntax/result association. They acquire no context and publish nothing.
 * Byte/fragment/scalar loops stay in the implementation. Predicate/analysis
 * outputs are values: no destruction on refusal or failure. These prospective
 * boundary checks do not substitute the current Paragraph projection. */
bool litryn_edit_replacement_valid(const void *data, size_t length, bool *out_horizontal);

bool litryn_edit_utf8_well_formed(const unsigned char *bytes, size_t length);

bool litryn_edit_selection_valid(const litryn_edit_text_context *context,
                                 litryn_authored_edit_selection selection);

/* Encoders borrow input and caller-owned destination. A NULL destination counts
 * required bytes before the caller allocates; false reports size overflow.
 * They retain neither buffer. Only finalized plans may own emitted payload. */
bool litryn_edit_append_escaped(unsigned char *destination, size_t *at, const unsigned char *bytes,
                                size_t length);

bool litryn_edit_ordinary_whitespace_at(const litryn_edit_text_context *context, size_t position,
                                        bool before, size_t *out_end,
                                        litryn_authored_edit_measurement *measurement);

bool litryn_edit_encode_literal(unsigned char *destination, size_t *at, const unsigned char *bytes,
                                size_t length, bool left_horizontal, bool right_horizontal,
                                bool pipe);

/* Whether typed text holding a `|` lands directly in a \\row's body, where it would end a cell
 * (LANGUAGE_12 §8): the encoder then writes `\\|` (pipe). Read from the text's checkpoint, and
 * only when the text holds one. */
litryn_result litryn_edit_pipe(const litryn_syntax_tree *syntax, size_t position, const void *text,
                               size_t length, bool *pipe, litryn_authored_edit_measurement *work);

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

bool litryn_edit_selected_word(const litryn_edit_text_context *context, size_t start, size_t end);

/* Borrowed, ordered source join edits and current CST Paragraph bounds.
 * No allocation or source copy. Returns at most one complete literal dot origin
 * to escape, or SIZE_MAX. The caller owns payload staging and finalization. */
struct litryn_authored_plan_edit;
/* Check seams in increasing index order against the complete prospective batch.
 * Earlier checks own lookahead through later deleted envelopes. True requests
 * an empty argument delimiter at this exact seam; body/gap captures refuse.
 * Callers own payload storage and must map selection/proofs after shielding. */
litryn_result litryn_edit_command_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const struct litryn_authored_plan_edit *edits, size_t count,
                                       size_t index, bool *terminate,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability);

/* Whether edit `index` of a complete prospective batch leaves `--`, a comment's opener whatever
 * follows it (as the plan's finalizer takes it), as the first non-blank bytes of a line it touches:
 * the line holding its start, or one beginning inside its payload. Text held none there, so any
 * found is new. *before counts the opener's hyphens retained just before the edit (0 to 2);
 * otherwise *after is the opener's offset into the prospective bytes from the edit's start. In text
 * read as code (the root, a code-body owner's body) any hyphen pair the edit makes opens a comment;
 * it is never *shieldable, since not every run of hyphens has a spelling there. */
litryn_result litryn_edit_comment_opener(const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         const struct litryn_authored_plan_edit *edits,
                                         size_t count, size_t index, bool *found, bool *shieldable,
                                         size_t *before, size_t *after,
                                         litryn_authored_edit_measurement *work);

/* Whether edit `index` starts just after a `\\-` escape and changes whether a hyphen follows it,
 * and so the escape's meaning: a discretionary hyphen, or the first of `\\--`'s two hyphens. */
litryn_result litryn_edit_escape_join(const litryn_source *source, const litryn_syntax_tree *syntax,
                                      const struct litryn_authored_plan_edit *edits, size_t count,
                                      size_t index, bool *changes,
                                      litryn_authored_edit_measurement *work);

/* Read-only guard for compound planners without a proved shielding/caret route: refuses a
 * changed `\\-` and a comment opener, except one that a single backslash in place of a
 * deletion-only edit shields (*shield). */
litryn_result litryn_edit_comment_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const struct litryn_authored_plan_edit *edits, size_t count,
                                       size_t index, bool *shield,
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

/* Checked Text-only entry: same external metadata, association and payload checks
 * as the general router. Owns and releases its Text/candidate on every exit;
 * only a finalized, detached plan can escape. Never routes structural targets. */
litryn_result litryn_edit_text_plan_create(litryn_allocator allocator,
                                           const litryn_authored_text_edit_request *request,
                                           litryn_authored_text_edit_plan **out_plan,
                                           litryn_authored_edit_disposition *out_disposition,
                                           litryn_authored_edit_capability *out_capability,
                                           litryn_authored_edit_measurement *out_measurement);

/* Request is nonnull; validates metadata and source association without copying. */
litryn_result litryn_edit_validate_text_request(const litryn_authored_text_edit_request *request);

#endif
