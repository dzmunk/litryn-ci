#ifndef LITRYN_EDITOR_VIEW_H
#define LITRYN_EDITOR_VIEW_H

#include "authored_profile.h"

#define LITRYN_EDITOR_VIEW_VERSION UINT32_C(11)

typedef enum litryn_editor_view_block_kind
{
    LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH = 0,
    LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED,
    LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE
} litryn_editor_view_block_kind;

typedef enum litryn_editor_view_unsupported_reason
{
    LITRYN_EDITOR_VIEW_UNSUPPORTED_AUTHORED_KIND = 0,
    LITRYN_EDITOR_VIEW_UNSUPPORTED_PROFILE_NOT_APPLICABLE,
    LITRYN_EDITOR_VIEW_UNSUPPORTED_PROFILE_FEATURE,
    LITRYN_EDITOR_VIEW_UNSUPPORTED_PROFILE_REJECTED
} litryn_editor_view_unsupported_reason;

typedef struct litryn_editor_view_block
{
    litryn_editor_view_block_kind kind;
    litryn_authored_handle owner;
    litryn_authored_handle paragraph;
    bool has_whole_origin;
    litryn_authored_origin whole_origin;
    size_t first_run;
    size_t run_count;
    bool empty;
    bool has_empty_insertion;
    litryn_authored_origin empty_insertion;
    litryn_editor_view_unsupported_reason unsupported_reason;
    litryn_authored_profile_reason profile_reason;
    /* Unsupported owners may have read-only recovery items, never writable runs. */
    size_t first_recovery;
    size_t recovery_count;
} litryn_editor_view_block;

typedef enum litryn_editor_recovery_kind
{
    LITRYN_EDITOR_RECOVERY_TEXT = 0,
    LITRYN_EDITOR_RECOVERY_SOURCE,
    LITRYN_EDITOR_RECOVERY_GAP,
    LITRYN_EDITOR_RECOVERY_DIAGNOSTIC
} litryn_editor_recovery_kind;

typedef struct litryn_editor_recovery_item
{
    litryn_editor_recovery_kind kind;
    size_t block;
    litryn_authored_handle owner;
    litryn_authored_kind owner_kind;
    /* Source-derived items use origin; synthetic diagnostics instead expose
     * the owner's whole/opener origin and the independently located issue.
     * No byte within a synthetic label is a source caret. All items are read-only. */
    litryn_authored_origin origin;
    bool has_opener;
    litryn_authored_origin opener;
    bool has_issue;
    litryn_authored_issue issue;
    /* Copied proof of this wrapper's direct CST Missing('}') at issue.origin.
     * Other missing syntax (including headers) is not an unclosed wrapper. */
    bool missing_closer;
    litryn_authored_text_fragment fragment;
} litryn_editor_recovery_item;

typedef struct litryn_editor_view_run
{
    size_t block;
    litryn_authored_handle text;
    size_t fragment_index;
    litryn_authored_text_fragment fragment;
    /* Suppressed horizontal source bytes in a retained LiteralBytes fragment. */
    size_t suppressed_prefix, suppressed_suffix;
    /* Same-Text ordinary suffix: extra source bytes and wholly hidden fragments.
     * The supplier fragment/provenance stays intact; its final visual edge spans
     * the complete sequence. A partial final literal keeps its visible run. */
    size_t ordinary_extension, ordinary_fragments;
    /* Same-Text ordinary formatting immediately before a hard break. The
     * authored command origin remains exact; this is derived editing coverage. */
    size_t line_prefix, line_prefix_fragments;
    litryn_authored_profile_mark strong;
    litryn_authored_profile_mark emphasis;
    litryn_authored_profile_mark strike;
} litryn_editor_view_run;

typedef struct litryn_editor_view_measurement
{
    size_t active_children_inspected;
    size_t authored_records_inspected;
    size_t syntax_records_inspected;
    size_t source_bytes_inspected;
    size_t profile_projections_attempted;
    size_t profile_contexts_consumed;
    size_t profile_events_consumed;
    size_t profile_fragments_consumed;
    size_t supported_blocks;
    size_t unsupported_blocks;
    size_t blocks_emitted;
    size_t runs_emitted;
    size_t allocation_calls;
    size_t allocated_bytes;
    size_t transient_profile_allocation_calls;
    size_t transient_profile_allocated_bytes;
    size_t live_bytes;
} litryn_editor_view_measurement;

typedef struct litryn_editor_view_text_measurement
{
    size_t source_bytes_read;
    size_t output_bytes;
} litryn_editor_view_text_measurement;

typedef struct litryn_editor_view_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
} litryn_editor_view_request;

typedef struct litryn_editor_view litryn_editor_view;

/* Private editor-presentation snapshot v7. Construction borrows source and CST
 * only for the call. The immutable snapshot borrows result through destruction
 * and all record queries. It retains source identity metadata and origins, but
 * no source, CST, token, or source-span pointer. Source remains the authority;
 * rebuild this disposable view after an edit. */
litryn_result litryn_editor_view_create(litryn_allocator allocator,
                                        const litryn_editor_view_request *request,
                                        litryn_editor_view **out_view);
void litryn_editor_view_destroy(litryn_editor_view *view);

litryn_u32 litryn_editor_view_version(const litryn_editor_view *view);
size_t litryn_editor_view_block_count(const litryn_editor_view *view);
size_t litryn_editor_view_run_count(const litryn_editor_view *view);
litryn_result litryn_editor_view_block_at(const litryn_editor_view *view, size_t index,
                                          litryn_editor_view_block *out_block);
litryn_result litryn_editor_view_run_at(const litryn_editor_view *view, size_t index,
                                        litryn_editor_view_run *out_run);
litryn_editor_view_measurement litryn_editor_view_measure(const litryn_editor_view *view);
size_t litryn_editor_view_recovery_count(const litryn_editor_view *view);
litryn_result litryn_editor_view_recovery_at(const litryn_editor_view *view, size_t index,
                                             litryn_editor_recovery_item *out_item);
/* Returns source bytes (Text escape fragments are decoded), or a synthetic
 * diagnostic label. Invalid UTF-8/NUL bytes remain exact; consumers choose a
 * safe display encoding, never reinterpret these bytes as markup. */
litryn_result litryn_editor_view_copy_recovery_text(const litryn_editor_view *view, size_t index,
                                                    const litryn_source *source,
                                                    litryn_source_id source_id, litryn_u64 revision,
                                                    size_t source_length, unsigned char *output,
                                                    size_t capacity, size_t *out_length);

/* Rechecks the current source association retained by this disposable view.
 * This is metadata/source-set validation, not a persistent source identity. */
litryn_result litryn_editor_view_validate_source(const litryn_editor_view *view,
                                                 const litryn_source *source,
                                                 litryn_source_id source_id, litryn_u64 revision,
                                                 size_t source_length);

/* Confirms the immutable result identity borrowed by this view. Result handles
 * are meaningful only under this exact construction-time owner. */
litryn_result litryn_editor_view_validate_result(const litryn_editor_view *view,
                                                 const litryn_authored_result *result);

/* Materializes one authored fragment. source_id/revision/length must describe a
 * matching current source. A NULL output is allowed only when capacity is zero
 * and still reports the required byte count. */
litryn_result litryn_editor_view_copy_run_text(
    const litryn_editor_view *view, size_t run, const litryn_source *source,
    litryn_source_id source_id, litryn_u64 revision, size_t source_length, unsigned char *output,
    size_t capacity, size_t *out_length, litryn_editor_view_text_measurement *out_measurement);

#endif
