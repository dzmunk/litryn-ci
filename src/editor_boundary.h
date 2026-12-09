#ifndef LITRYN_EDITOR_BOUNDARY_H
#define LITRYN_EDITOR_BOUNDARY_H

#include "authored_profile.h"

/* Shared Unicode stream work; querying a boundary grants no edit permission.
 * Implemented by editor_delete.c so navigation and deletion use one stream. */
typedef struct litryn_editor_delete_pass_measurement
{
    size_t bytes_decoded;
    size_t spans_visited;
    size_t fragments_visited;
    size_t scalars_emitted;
    size_t boundary_calls;
} litryn_editor_delete_pass_measurement;

/* Read-only projected-Paragraph traversal. At a shared logical boundary, left
 * lands before the next content and right after the previous content. No seam
 * validation/deletion permission is implied. resolve validates and retains the
 * supplied logical boundary without advancing. Non-grapheme candidates refuse.
 * Caller supplies the freshly acquired canonical projection for this exact source,
 * revision and result, as with the borrowed projection in deletion domains. */
typedef enum litryn_editor_boundary_outcome
{
    LITRYN_EDITOR_BOUNDARY_FOUND = 0,
    LITRYN_EDITOR_BOUNDARY_EDGE,
    LITRYN_EDITOR_BOUNDARY_UNSUPPORTED
} litryn_editor_boundary_outcome;

litryn_result litryn_editor_boundary_query(const litryn_source *source, litryn_u64 revision,
                                           const litryn_authored_profile_projection *projection,
                                           size_t start, size_t end, size_t caret, bool backward,
                                           bool resolve,
                                           litryn_editor_boundary_outcome *out_outcome,
                                           size_t *out_position,
                                           litryn_editor_delete_pass_measurement *out_measurement);

/* Validate two exact source representatives in one complete logical Paragraph.
 * Formatting retains every scalar: no deletion candidate or survivor seam is
 * constructed. The entire projection is decoded and segmented, including suffix.
 * Outputs remain unchanged on operational error. */
litryn_result
litryn_editor_boundary_validate_range(const litryn_source *source, litryn_u64 revision,
                                      const litryn_authored_profile_projection *projection,
                                      size_t visible_start, size_t visible_end, size_t start,
                                      size_t end, bool *out_valid,
                                      litryn_editor_delete_pass_measurement *out_measurement);

/* Concatenation keeps one stateful stream and validates the surviving join
 * boundary, including the complete right suffix. No source mutation. */
litryn_result litryn_editor_boundary_validate_join(
    const litryn_source *source, litryn_u64 revision,
    const litryn_authored_profile_projection *left, size_t left_start, size_t left_end,
    const litryn_authored_profile_projection *right, size_t right_start, size_t right_end,
    bool *out_valid, litryn_editor_delete_pass_measurement *out_measurement);

#endif
