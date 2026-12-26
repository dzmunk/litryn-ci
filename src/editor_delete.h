#ifndef LITRYN_EDITOR_DELETE_H
#define LITRYN_EDITOR_DELETE_H
#include "authored_edit.h"
#include "editor_boundary.h"

typedef enum litryn_editor_delete_outcome
{
    LITRYN_EDITOR_DELETE_SELECTED = 0,
    LITRYN_EDITOR_DELETE_EDGE,
    LITRYN_EDITOR_DELETE_NONINTERACTIVE,
    LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY,
    LITRYN_EDITOR_DELETE_UNREPRESENTABLE,
    LITRYN_EDITOR_DELETE_MERGED_SEAM
} litryn_editor_delete_outcome;

typedef struct litryn_editor_delete_measurement
{
    litryn_editor_delete_pass_measurement original;
    litryn_editor_delete_pass_measurement surviving;
    size_t state_bytes; /* sizeof pass state, not total traversal/call stack. */
    size_t text_buffer_bytes_copied;
    size_t allocation_calls;
} litryn_editor_delete_measurement;

typedef struct litryn_editor_delete_selection
{
    litryn_editor_delete_outcome outcome;
    size_t start, end;
    bool retained_prefix;
} litryn_editor_delete_selection;

/* Test hook: the collapsed selector, discover then survivors, through which the work-sharing
 * harness (tests/unicode/work_sharing.c) compares this file's production, reference and observed
 * copies. Caller supplies validated current sole-Text domain and exact scalar caret.
 * Two forward source-span passes, no allocation/materialization/retained state.
 * Operational errors preserve outputs. Invalid literal suffix rejects the Text. */
litryn_result litryn_editor_delete_select(const litryn_source *source, litryn_u64 revision,
                                          const litryn_authored_result *result,
                                          litryn_authored_handle text,
                                          litryn_authored_delete_domain domain, size_t caret,
                                          bool backward,
                                          litryn_editor_delete_selection *out_selection,
                                          litryn_editor_delete_measurement *out_measurement);

/* SELECTED certifies an exact removable extent: one cluster from discover, or
 * a grapheme-aligned range from validate_range. Survivors accepts only either
 * authentic result on the same unchanged domain/source inputs; never a caller-
 * fabricated selection. Both producers validate the complete original Text. */
litryn_result litryn_editor_delete_validate_range(
    const litryn_source *source, litryn_u64 revision, const litryn_authored_result *result,
    litryn_authored_handle text, litryn_authored_delete_domain domain, size_t start, size_t end,
    litryn_editor_delete_selection *out_selection,
    litryn_editor_delete_pass_measurement *out_measurement);

litryn_result litryn_editor_delete_discover(const litryn_source *source, litryn_u64 revision,
                                            const litryn_authored_result *result,
                                            litryn_authored_handle text,
                                            litryn_authored_delete_domain domain, size_t caret,
                                            bool backward,
                                            litryn_editor_delete_selection *out_selection,
                                            litryn_editor_delete_pass_measurement *out_measurement);
litryn_result litryn_editor_delete_survivors(
    const litryn_source *source, litryn_u64 revision, const litryn_authored_result *result,
    litryn_authored_handle text, litryn_authored_delete_domain domain,
    litryn_editor_delete_selection selected, litryn_editor_delete_selection *out_selection,
    litryn_editor_delete_pass_measurement *out_measurement);

/* Endpoints have separately passed complete-Paragraph validation. Stream only
 * retained edge content through the same stateful survivor check, without a
 * synthetic Paragraph boundary or a fabricated single-Paragraph candidate. */
litryn_result litryn_editor_delete_validate_document_seam(
    const litryn_source *source, litryn_u64 revision, const litryn_authored_formatted_text *left,
    size_t start, const litryn_authored_formatted_text *right, size_t end, bool *out_valid,
    litryn_editor_delete_pass_measurement *out_measurement);

/* The Unicode seams of an edit read in displayed text: `left` is the kept text before it from a
 * grapheme boundary (its paragraph's start), `payload` the typed text replacing it (may be empty)
 * and `right` the kept text after it (its first grapheme is enough). *out_valid is whether every
 * seam between two nonempty parts is a grapheme boundary of the one stateful stream they make, as
 * the result shows it, and all three are strict UTF-8 (a typed tab is one U+0020). *out_joined is
 * how many of `right`'s bytes continue the grapheme before it (a combining mark joined to the
 * letter before), 0 when that seam is a boundary or a part is not UTF-8. Bounded state, no
 * allocation; the measurement counts decoded bytes, scalars and boundary calls. */
litryn_result litryn_editor_delete_validate_text_seam(
    const unsigned char *left, size_t left_length, const unsigned char *payload,
    size_t payload_length, const unsigned char *right, size_t right_length, bool *out_valid,
    size_t *out_joined, litryn_editor_delete_pass_measurement *out_measurement);

size_t litryn_editor_delete_state_bytes(void);
/* Complete original endpoints are validated separately. This pass streams only
 * retained edge content plus literal payload and checks both result seams. */
litryn_result litryn_editor_boundary_validate_replacement(
    const litryn_source *source, litryn_u64 revision, const litryn_authored_formatted_text *left,
    size_t start, const litryn_authored_formatted_text *right, size_t end, const void *payload,
    size_t length, bool *out_valid, litryn_editor_delete_pass_measurement *out_measurement);

#endif
