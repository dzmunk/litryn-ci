#ifndef LITRYN_AUTHORED_PROFILE_H
#define LITRYN_AUTHORED_PROFILE_H

#include "litryn/authored.h"
#include "litryn/syntax.h"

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
    LITRYN_AUTHORED_PROFILE_CONTEXT_UNDERLINE,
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
    litryn_authored_profile_mark local_underline;
    litryn_authored_profile_mark effective_strong;
    litryn_authored_profile_mark effective_emphasis;
    litryn_authored_profile_mark effective_strike;
    litryn_authored_profile_mark effective_underline;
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
    /* An inline object (LANGUAGE §5) in a windowed projection: one opaque atom of its
     * paragraph's flow, its owner the construct and fragment_length its whole extent. Visible,
     * never text: a range wholly over it, with text around or none, is the anchored planner's. */
    LITRYN_AUTHORED_PROFILE_ATOM,
    /* The same where the request asks for pieces, inside the window too: what a format of the text
     * around it takes whole, carries or passes over (litryn_authored_profile_projection_piece). */
    LITRYN_AUTHORED_PROFILE_PIECE
} litryn_authored_profile_event_kind;

/* What a format does with a piece of its paragraph's flow that is not plain text. */
typedef enum litryn_authored_profile_piece_kind
{
    LITRYN_AUTHORED_PROFILE_PIECE_TEXT = 0, /* Shows marks and text properties: code, a \ref, a
                                             * field, a note's mark, what a command makes. */
    LITRYN_AUTHORED_PROFILE_PIECE_MATHS,    /* Shows text properties, no mark. */
    LITRYN_AUTHORED_PROFILE_PIECE_OBJECT,   /* Shows neither. */
    LITRYN_AUTHORED_PROFILE_PIECE_PROBLEM   /* Source with a problem: its bytes are left alone. */
} litryn_authored_profile_piece_kind;

typedef struct litryn_authored_profile_piece
{
    litryn_authored_profile_piece_kind kind;
    size_t start, end;
    /* A \verb's literal text, which may be formatted in part; empty for any other piece. */
    size_t text_start, text_end;
    bool elsewhere; /* A document command's use: its text is made elsewhere, so no caret of this
                     * paragraph's stands at the use's own ends. */
} litryn_authored_profile_piece;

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
 * written in text (LANGUAGE §5), which source alone cannot tell from a call. Operation-local;
 * unset, none is. */
typedef struct litryn_authored_realized
{
    bool (*object)(const void *context, litryn_authored_handle construct);
    const void *context;
    /* Whether a problem's stand-in answered it (LANGUAGE "Problems and their stand-ins"), as an
     * unknown command's, which source alone cannot tell from a document command's use either. */
    bool (*problem)(const void *context, litryn_authored_handle construct);
} litryn_authored_realized;

static inline bool litryn_authored_realized_object(litryn_authored_realized realized,
                                                   litryn_authored_handle construct)
{
    return realized.object && realized.object(realized.context, construct);
}

static inline bool litryn_authored_realized_problem(litryn_authored_realized realized,
                                                    litryn_authored_handle construct)
{
    return realized.problem && realized.problem(realized.context, construct);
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
    /* As windowed, of a body's children: the paragraph of [window_start, window_end] and the
     * nearest with text on each side of it are projected and no other; its structure is read as in
     * a whole projection. */
    bool bounded;
    size_t window_start, window_end;
    bool pieces; /* A windowed projection for a format: LITRYN_AUTHORED_PROFILE_PIECE. */
    /* A windowed projection takes each as one atom of its paragraph's flow. */
    litryn_authored_realized realized;
} litryn_authored_profile_request;

typedef struct litryn_authored_profile_projection litryn_authored_profile_projection;

litryn_result litryn_authored_profile_root_content(const litryn_authored_result *result,
                                                   litryn_authored_handle *out_body,
                                                   litryn_authored_origin *out_origin);

void litryn_authored_profile_projection_destroy(litryn_authored_profile_projection *projection);

litryn_authored_profile_disposition litryn_authored_profile_projection_disposition(
    const litryn_authored_profile_projection *projection);
/* Test hook: why a projection was refused, which the refusal tests check. */
litryn_authored_profile_reason
litryn_authored_profile_projection_reason(const litryn_authored_profile_projection *projection);
size_t litryn_authored_profile_projection_block_count(
    const litryn_authored_profile_projection *projection);
size_t litryn_authored_profile_projection_context_count(
    const litryn_authored_profile_projection *projection);
size_t litryn_authored_profile_projection_event_count(
    const litryn_authored_profile_projection *projection);

litryn_result
litryn_authored_profile_projection_piece(const litryn_authored_profile_projection *projection,
                                         size_t event, litryn_authored_profile_piece *out);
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
litryn_authored_profile_measurement litryn_authored_profile_projection_measurement(
    const litryn_authored_profile_projection *projection);

/* The private built-in profile under a current Content owner (the null handle for none).
 * Construction borrows inputs only for the call. The projection borrows result through
 * destruction and every query; it retains no source, CST, token, or source-span pointer.
 * Rejection is a successful, immutable report. Operational failure preserves the output. No
 * forward permission. root == content projects its transparent inline flow, not a fabricated CST
 * Paragraph. Consumers must check every separator, including empty flows. */
litryn_result litryn_authored_profile_project_content(litryn_allocator, litryn_authored_handle,
                                                      const litryn_authored_profile_request *,
                                                      litryn_authored_profile_projection **);

/* Whether `core` holds text a range plans in place, within it: a heading, a list or its item, a
 * figure or its caption, a table, its row or its cell. A range never leaves such a container and
 * its options stay untouched (litryn_edit_format_projection_scopes). */
static inline bool litryn_authored_text_container(litryn_authored_core_form core)
{
    return core == LITRYN_AUTHORED_CORE_HEADING || core == LITRYN_AUTHORED_CORE_LIST ||
           core == LITRYN_AUTHORED_CORE_ITEM || core == LITRYN_AUTHORED_CORE_FIGURE ||
           core == LITRYN_AUTHORED_CORE_CAPTION || core == LITRYN_AUTHORED_CORE_TABLE ||
           core == LITRYN_AUTHORED_CORE_ROW || core == LITRYN_AUTHORED_CORE_CELL;
}

/* What an edit beside a construct written apart in a body, between paragraphs, asks of it. */
typedef enum litryn_authored_neighbour_purpose
{
    /* Whether it stands as a paragraph does: new text beside it is set apart by a blank line,
     * and a range beside it, parted from it by a separator, never takes it in. Every construct
     * does but an empty paragraph's marker and a `\break`, which are read as markers, and the
     * document's own settings. */
    LITRYN_AUTHORED_STANDS_APART,
    /* Whether it holds a caret, so an empty paragraph beside it is not the last place to type:
     * text it holds (a `\verb`'s and a link's included), an empty paragraph's marker or the line
     * of displayed maths. Generated text (the contents, the endnotes, a note's mark, a field), an
     * object, a declared command's output and a `\break` take none. */
    LITRYN_AUTHORED_HOLDS_CARET
} litryn_authored_neighbour_purpose;

/* Whether a complete `core` written apart in a body answers `purpose`. */
static inline bool litryn_authored_block_neighbour(litryn_authored_core_form core,
                                                   litryn_authored_neighbour_purpose purpose)
{
    const bool caret = purpose == LITRYN_AUTHORED_HOLDS_CARET;
    switch (core)
    {
        case LITRYN_AUTHORED_CORE_HEADING:
        case LITRYN_AUTHORED_CORE_LIST:
        case LITRYN_AUTHORED_CORE_ITEM:
        case LITRYN_AUTHORED_CORE_FIGURE:
        case LITRYN_AUTHORED_CORE_CAPTION:
        case LITRYN_AUTHORED_CORE_TABLE:
        case LITRYN_AUTHORED_CORE_ROW:
        case LITRYN_AUTHORED_CORE_CELL:
        case LITRYN_AUTHORED_CORE_BLOCK:
        case LITRYN_AUTHORED_CORE_LISTING:
        case LITRYN_AUTHORED_CORE_EQUATION:
        case LITRYN_AUTHORED_CORE_CODE:
        case LITRYN_AUTHORED_CORE_LINK:
            return true;
        case LITRYN_AUTHORED_CORE_NONE:
        case LITRYN_AUTHORED_CORE_STYLE:
        case LITRYN_AUTHORED_CORE_CONTENTS:
        case LITRYN_AUTHORED_CORE_ENDNOTES:
        case LITRYN_AUTHORED_CORE_FOOTNOTE:
        case LITRYN_AUTHORED_CORE_ENDNOTE:
        case LITRYN_AUTHORED_CORE_REF:
        case LITRYN_AUTHORED_CORE_PAGE_NUMBER:
        case LITRYN_AUTHORED_CORE_PAGE_COUNT:
        case LITRYN_AUTHORED_CORE_TODAY:
        case LITRYN_AUTHORED_CORE_ANCHORED:
        case LITRYN_AUTHORED_CORE_FIGURE_VISUAL:
            return !caret;
        case LITRYN_AUTHORED_CORE_BLANKLINE:
            return caret;
        case LITRYN_AUTHORED_CORE_BREAK:
        case LITRYN_AUTHORED_CORE_DOCUMENT:
            return false;
    }
    return false;
}
#endif
