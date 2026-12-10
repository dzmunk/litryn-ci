#ifndef LITRYN_AUTHORED_PROFILE_H
#define LITRYN_AUTHORED_PROFILE_H

#include "litryn/authored.h"
#include "litryn/syntax.h"

#define LITRYN_AUTHORED_PROFILE_VERSION UINT32_C(16)
#define LITRYN_AUTHORED_PROFILE_INDEX_NONE SIZE_MAX

typedef enum litryn_authored_profile_disposition
{
    LITRYN_AUTHORED_PROFILE_VALID = 0,
    LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
    LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
    LITRYN_AUTHORED_PROFILE_REJECTED
} litryn_authored_profile_disposition;

typedef enum litryn_authored_profile_reason
{
    LITRYN_AUTHORED_PROFILE_REASON_NONE = 0,
    LITRYN_AUTHORED_PROFILE_REASON_ROOT_KIND,
    LITRYN_AUTHORED_PROFILE_REASON_ROOT_CONTENT,
    LITRYN_AUTHORED_PROFILE_REASON_QUALIFIED_NAME,
    LITRYN_AUTHORED_PROFILE_REASON_POSITIONAL_ARGUMENT,
    LITRYN_AUTHORED_PROFILE_REASON_UNKNOWN_PROPERTY,
    LITRYN_AUTHORED_PROFILE_REASON_DUPLICATE_PROPERTY,
    LITRYN_AUTHORED_PROFILE_REASON_COMPUTED_PROPERTY,
    LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE,
    LITRYN_AUTHORED_PROFILE_REASON_MISSING_BODY,
    LITRYN_AUTHORED_PROFILE_REASON_BODY_SHAPE,
    LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT,
    LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE
} litryn_authored_profile_reason;

typedef enum litryn_authored_profile_root_kind
{
    LITRYN_AUTHORED_PROFILE_ROOT_PARAGRAPH = 0,
    LITRYN_AUTHORED_PROFILE_ROOT_STYLE,
    LITRYN_AUTHORED_PROFILE_ROOT_BLANKLINE,
    LITRYN_AUTHORED_PROFILE_ROOT_CONTENT
} litryn_authored_profile_root_kind;

typedef enum litryn_authored_profile_context_kind
{
    LITRYN_AUTHORED_PROFILE_CONTEXT_PARAGRAPH = 0,
    LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE,
    LITRYN_AUTHORED_PROFILE_CONTEXT_STRONG,
    LITRYN_AUTHORED_PROFILE_CONTEXT_EMPHASIS,
    LITRYN_AUTHORED_PROFILE_CONTEXT_STRIKE,
    /* A prose script, `^{…}` or `_{…}`: a wrapper with no mark of its own; the planner reads it
     * from the context path. */
    LITRYN_AUTHORED_PROFILE_CONTEXT_SUPERSCRIPT,
    LITRYN_AUTHORED_PROFILE_CONTEXT_SUBSCRIPT
} litryn_authored_profile_context_kind;

typedef enum litryn_authored_profile_mark_value
{
    LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED = 0,
    LITRYN_AUTHORED_PROFILE_MARK_FALSE,
    LITRYN_AUTHORED_PROFILE_MARK_TRUE
} litryn_authored_profile_mark_value;

typedef struct litryn_authored_profile_mark
{
    litryn_authored_profile_mark_value value;
    /* Direct properties name their binding and value origin; formatting commands
     * name their wrapper and whole origin. Both associations borrow the result. */
    bool has_supplier;
    litryn_authored_handle supplier;
    litryn_authored_origin origin;
} litryn_authored_profile_mark;

typedef struct litryn_authored_profile_context
{
    litryn_authored_profile_context_kind kind;
    litryn_authored_handle owner;
    size_t parent;
    litryn_authored_profile_mark local_strong;
    litryn_authored_profile_mark local_emphasis;
    litryn_authored_profile_mark local_strike;
    litryn_authored_profile_mark effective_strong;
    litryn_authored_profile_mark effective_emphasis;
    litryn_authored_profile_mark effective_strike;
    /* The prose script holding it, `^{…}` or `_{…}`, inherited as the marks are; a script holds no
     * other, so at most one is TRUE. */
    litryn_authored_profile_mark effective_superscript;
    litryn_authored_profile_mark effective_subscript;
    bool has_whole_origin;
    bool has_open_origin;
    bool has_close_origin;
    litryn_authored_origin whole_origin;
    litryn_authored_origin open_origin;
    litryn_authored_origin close_origin;
} litryn_authored_profile_context;

typedef enum litryn_authored_profile_event_kind
{
    LITRYN_AUTHORED_PROFILE_CONTEXT_BEGIN = 0,
    LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT,
    LITRYN_AUTHORED_PROFILE_CONTEXT_END,
    LITRYN_AUTHORED_PROFILE_PARAGRAPH_SEPARATOR,
    /* An inline object (LANGUAGE_12 §5) in a windowed projection: one opaque atom of its
     * paragraph's flow, its owner the construct and fragment_length its whole extent. Visible,
     * never text: a range wholly over it, with text around or none, is the anchored planner's. */
    LITRYN_AUTHORED_PROFILE_ATOM
} litryn_authored_profile_event_kind;

typedef struct litryn_authored_profile_event
{
    litryn_authored_profile_event_kind kind;
    size_t context;
    litryn_authored_handle owner;
    size_t fragment;
    size_t fragment_length; /* Cached real source extent; no second fragment query. */
    /* Paragraph projection only; the authored fragment and origin stay whole. */
    size_t suppressed_prefix, suppressed_suffix;
    /* Same-Text ordinary suffix: extra source bytes and wholly hidden fragments.
     * The supplier fragment/provenance stays intact; its final visual edge spans
     * the complete sequence. A partial final literal keeps its visible run. */
    size_t ordinary_extension, ordinary_fragments;
    /* Same-Text ordinary formatting immediately before a hard break. The
     * authored command origin remains exact; this is derived editing coverage. */
    size_t line_prefix, line_prefix_fragments;
} litryn_authored_profile_event;

typedef struct litryn_authored_profile_block
{
    litryn_authored_profile_root_kind kind;
    litryn_authored_handle owner;
    litryn_authored_handle paragraph;
    litryn_authored_handle content;
    size_t root_context;
    size_t first_event;
    size_t event_count;
    bool has_empty_insertion;
    litryn_authored_origin empty_insertion;
} litryn_authored_profile_block;

typedef struct litryn_authored_profile_diagnostic
{
    litryn_authored_profile_reason reason;
    litryn_authored_handle owner;
    bool has_origin;
    litryn_authored_origin origin;
} litryn_authored_profile_diagnostic;

typedef struct litryn_authored_profile_measurement
{
    size_t authored_records_inspected;
    size_t syntax_records_inspected;
    size_t source_bytes_inspected;
    size_t contexts_created;
    size_t events_created;
    size_t fragments_projected;
    size_t maximum_depth;
    size_t allocation_calls;
    size_t allocated_bytes;
    size_t live_bytes;
} litryn_authored_profile_measurement;

/* Whether the publication realized a construct as one object of its line: an artwork's use
 * written in text (LANGUAGE_12 §5), which source alone cannot tell from a call. Operation-local;
 * unset, none is. */
typedef struct litryn_authored_realized
{
    bool (*object)(const void *context, litryn_authored_handle construct);
    const void *context;
} litryn_authored_realized;

static inline bool litryn_authored_realized_object(litryn_authored_realized realized,
                                                   litryn_authored_handle construct)
{
    return realized.object && realized.object(realized.context, construct);
}

typedef struct litryn_authored_profile_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle root;
    /* A range's projection: structure in a paragraph of transparent flow that a
     * separator parts from [window_start, window_end] is an opaque neighbour, never projected. */
    bool windowed;
    size_t window_start, window_end;
    /* A windowed projection takes each as one atom of its paragraph's flow. */
    litryn_authored_realized realized;
} litryn_authored_profile_request;

typedef struct litryn_authored_profile_projection litryn_authored_profile_projection;

/* Shared private association helpers for consumers of the current profile. */
litryn_result litryn_authored_profile_validate_association(const litryn_source *source,
                                                           const litryn_syntax_tree *syntax,
                                                           const litryn_authored_result *result,
                                                           litryn_source_id source_id,
                                                           litryn_u64 expected_revision,
                                                           size_t expected_length);
litryn_result litryn_authored_profile_root_content(const litryn_authored_result *result,
                                                   litryn_authored_handle *out_body,
                                                   litryn_authored_origin *out_origin);

/* Private built-in profile v4. Construction borrows inputs only for the call.
 * The projection borrows result through destruction and every query; it retains
 * no source, CST, token, or source-span pointer. Rejection is a successful,
 * immutable report. Operational failure preserves *out_projection. */
litryn_result litryn_authored_profile_project(litryn_allocator allocator,
                                              const litryn_authored_profile_request *request,
                                              litryn_authored_profile_projection **out_projection);
void litryn_authored_profile_projection_destroy(litryn_authored_profile_projection *projection);

litryn_u32
litryn_authored_profile_projection_version(const litryn_authored_profile_projection *projection);
litryn_authored_profile_disposition litryn_authored_profile_projection_disposition(
    const litryn_authored_profile_projection *projection);
litryn_authored_profile_reason
litryn_authored_profile_projection_reason(const litryn_authored_profile_projection *projection);
size_t litryn_authored_profile_projection_block_count(
    const litryn_authored_profile_projection *projection);
size_t litryn_authored_profile_projection_context_count(
    const litryn_authored_profile_projection *projection);
size_t litryn_authored_profile_projection_event_count(
    const litryn_authored_profile_projection *projection);
size_t litryn_authored_profile_projection_diagnostic_count(
    const litryn_authored_profile_projection *projection);

litryn_result
litryn_authored_profile_projection_block(const litryn_authored_profile_projection *projection,
                                         size_t index, litryn_authored_profile_block *out_block);
litryn_result
litryn_authored_profile_projection_context(const litryn_authored_profile_projection *projection,
                                           size_t index,
                                           litryn_authored_profile_context *out_context);
litryn_result
litryn_authored_profile_projection_event(const litryn_authored_profile_projection *projection,
                                         size_t index, litryn_authored_profile_event *out_event);
litryn_result
litryn_authored_profile_projection_fragment(const litryn_authored_profile_projection *projection,
                                            size_t event,
                                            litryn_authored_text_fragment *out_fragment);
litryn_result
litryn_authored_profile_projection_diagnostic(const litryn_authored_profile_projection *projection,
                                              size_t index,
                                              litryn_authored_profile_diagnostic *out_diagnostic);
litryn_authored_profile_measurement litryn_authored_profile_projection_measurement(
    const litryn_authored_profile_projection *projection);

/* Same profile under an explicit current Content owner. No forward permission.
 * root == content projects its transparent inline flow, not a fabricated CST
 * Paragraph. Consumers must check every separator, including empty flows. */
litryn_result litryn_authored_profile_project_content(litryn_allocator, litryn_authored_handle,
                                                      const litryn_authored_profile_request *,
                                                      litryn_authored_profile_projection **);
#endif
