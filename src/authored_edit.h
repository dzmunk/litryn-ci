#ifndef LITRYN_AUTHORED_EDIT_H
#define LITRYN_AUTHORED_EDIT_H

#include "authored_plan.h"
#include "authored_profile.h"

/* Private authored-edit command contract. Handles are valid only in request.result;
 * the returned caret is a current/new source coordinate, never a persistent
 * anchor or a semantic handle for the next result. */
typedef enum litryn_authored_edit_target_kind
{
    LITRYN_AUTHORED_EDIT_TEXT,
    LITRYN_AUTHORED_EDIT_EMPTY_BODY,
    /* Whole source-marker replacement at its command-start target. */
    LITRYN_AUTHORED_EDIT_BLANKLINE,
    LITRYN_AUTHORED_EDIT_PARAGRAPH_START
} litryn_authored_edit_target_kind;

typedef enum litryn_authored_edit_line_ending
{
    LITRYN_AUTHORED_EDIT_LINE_LF = 0,
    LITRYN_AUTHORED_EDIT_LINE_CRLF,
    LITRYN_AUTHORED_EDIT_LINE_CR
} litryn_authored_edit_line_ending;

/* Explicit supplied-Content scope. This is not admission through the root editor.
 * Text replacement stays within one clean Text and is single-line strict UTF-8.
 * Structural plans stay within the checked Content interior and reuse the root
 * Paragraph mechanics. No delimiter/header/other-input authority is implied.
 * The caller must separately prove any command/forwarding permission. */
typedef struct litryn_authored_content_scope
{
    litryn_authored_handle content;
    size_t records, bytes; /* Separate authored/syntax/fragment caps; source/context bytes. */
    /* A range's projections leave structure parted from [start, end] by a separator opaque
     * (litryn_authored_profile_request.windowed); unset, everything is projected. */
    bool windowed;
    size_t window_start, window_end;
    /* Format only: a Paragraph whose whole projection refuses for a container it holds (a cell, an
     * item, a caption) is looked through to the container's own Paragraph (inline wrappers and
     * named formats are written there); unset, such a Paragraph refuses. */
    bool containers;
    /* The constructs the publication realized as one object each: a windowed projection takes
     * each as one atom of its paragraph's flow, as it does an inline group. */
    litryn_authored_realized realized;
} litryn_authored_content_scope;

typedef struct litryn_authored_text_edit_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_edit_target_kind target_kind;
    litryn_authored_handle target;
    litryn_authored_edit_selection selection;
    const void *replacement;
    size_t replacement_length;
    litryn_authored_edit_line_ending line_ending;
    const litryn_authored_content_scope
        *content_scope; /* Operation-local; plans never retain it. */
    /* Constructs the publication realized as one object of their line each, which the deletion
     * planners remove whole. Operation-local, as content_scope. */
    litryn_authored_realized realized;
} litryn_authored_text_edit_request;

litryn_result litryn_authored_content_blankline_query(litryn_allocator,
                                                      const litryn_authored_text_edit_request *,
                                                      litryn_authored_content_scope,
                                                      litryn_authored_origin *,
                                                      litryn_authored_edit_capability *,
                                                      litryn_authored_edit_measurement *);

litryn_result litryn_authored_content_text_query(litryn_allocator allocator,
                                                 const litryn_authored_text_edit_request *request,
                                                 litryn_authored_content_scope scope,
                                                 litryn_authored_edit_selection *out_selection,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement);
litryn_result litryn_authored_content_text_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_content_scope scope, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Structural intentions under an explicit supplied Content. BREAK admits a
 * collapsed site or one noncollapsed Text-target range; empty result sides persist
 * as markers. Other structural intentions remain collapsed-only. Scope proves
 * ownership, not the caller's forward permission. */
typedef enum litryn_authored_content_action
{
    LITRYN_AUTHORED_CONTENT_BREAK,
    LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD,
    LITRYN_AUTHORED_CONTENT_DELETE_FORWARD,
    LITRYN_AUTHORED_CONTENT_REPLACE
} litryn_authored_content_action;

litryn_result litryn_authored_content_structure_plan_create(
    litryn_allocator, const litryn_authored_text_edit_request *, litryn_authored_content_scope,
    litryn_authored_content_action, litryn_authored_text_edit_plan **,
    litryn_authored_edit_disposition *, litryn_authored_edit_capability *,
    litryn_authored_edit_measurement *);

typedef struct litryn_authored_paragraph_split_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle paragraph;
    litryn_authored_handle text;
    litryn_authored_edit_selection selection;
    litryn_authored_edit_line_ending line_ending;
} litryn_authored_paragraph_split_request;

typedef struct litryn_authored_paragraph_join_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle left;
    litryn_authored_handle right;
    litryn_authored_edit_join_separator separator;
} litryn_authored_paragraph_join_request;

typedef struct litryn_authored_inline_format_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle text;
    litryn_authored_edit_selection selection;
    litryn_authored_edit_wrapper_state state;
} litryn_authored_inline_format_request;

/* Current association for Paragraph/Text planning. Each entry owns admission:
 * ordinary domains require the sole direct Text, while fixed-format operations
 * admit a checked leaf under Strong/Emphasis/Strike. Selection stays source-exact.
 * Body-only structural validation can omit the Text/selection fields. */
typedef struct litryn_authored_paragraph_text_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle paragraph;
    litryn_authored_handle text;
    litryn_authored_edit_selection selection;
    const void *replacement;
    size_t replacement_length;
} litryn_authored_paragraph_text_request;

/* Route one collapsed caret in an root-Content Paragraph, either direct Text or
 * an admitted canonical Strong/Emphasis/Strike leaf. */
typedef struct litryn_authored_paragraph_break_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle paragraph;
    litryn_authored_handle text;
    litryn_authored_edit_selection caret;
    litryn_authored_edit_line_ending line_ending;
} litryn_authored_paragraph_break_request;

/* Shared private association check used by visual action routing before it can
 * delegate to a command-specific planner. */
litryn_result litryn_authored_edit_validate_state(const litryn_source *source,
                                                  const litryn_syntax_tree *syntax,
                                                  const litryn_authored_result *result,
                                                  litryn_source_id source_id,
                                                  litryn_u64 expected_revision,
                                                  size_t expected_length);

/* Planning is read-only and copies all insertion bytes. On operational failure,
 * outputs are unchanged. A valid unsupported request returns OK, no plan, and
 * UNSUPPORTED plus a precise capability. The allocator is borrowed through plan
 * destruction. source must stay alive for application; syntax/result need not. */
/* Source-derived vacant BlockFlow position. No authored node or Text is invented.
 * A slot is a current root-Content child boundary; a position query must match its
 * canonical content-side insertion position exactly. Outputs are atomic. */
typedef struct litryn_authored_paragraph_gap
{
    litryn_authored_handle body, left, right;
    size_t start, end, position, slot, slot_count;
} litryn_authored_paragraph_gap;

litryn_result litryn_authored_paragraph_gap_query(
    const litryn_authored_text_edit_request *request, bool by_position, size_t key,
    litryn_authored_paragraph_gap *out_gap, litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Explicit supplied-Content query. Uses the same canonical gap/trivia predicate
 * as the root editor, with the checked BODY interior and scoped work limits. */
litryn_result litryn_authored_content_gap_query(const litryn_authored_text_edit_request *,
                                                litryn_authored_content_scope, size_t slot,
                                                litryn_authored_paragraph_gap *,
                                                litryn_authored_edit_capability *,
                                                litryn_authored_edit_measurement *);

/* Only BLANKLINE and PARAGRAPH_START targets are accepted. A NULL replacement
 * requires zero length for both intentions. Enter otherwise ignores payload
 * contents; literal input requires nonempty valid replacement text. Invalid
 * arguments preserve every output; well-formed unsupported input publishes the
 * normal capability result. */
litryn_result litryn_authored_paragraph_position_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request, bool enter,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

litryn_result litryn_authored_text_edit_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Structural planners publish the same owned plan and use the same application
 * and query functions as literal replacement. Split consumes a direct-Text
 * caret/horizontal selection; join consumes the checked gap between two adjacent
 * active-Content Paragraphs. ParagraphBreak accepts only a collapsed caret and
 * routes start/middle/end, including retained presentation wrappers across the separator. */
litryn_result litryn_authored_paragraph_split_plan_create(
    litryn_allocator allocator, const litryn_authored_paragraph_split_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);
litryn_result litryn_authored_paragraph_join_plan_create(
    litryn_allocator allocator, const litryn_authored_paragraph_join_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Set the named format on an exact nonempty single-Text substring in an ordinary
 * Paragraph. Multiple supported fragments/atoms may participate, never HardBreak.
 * ON ensures the effective kind; OFF splits all matching canonical ancestors,
 * preserving other kinds and unselected content. Effective ON/absent OFF are no-ops.
 * Direct entry validates source/CST/owner, scalar/atom and prospective syntax facts.
 * The optional visual action supplies full-Paragraph Unicode grapheme validation.
 * The entry point supplies the kind; the shared request cannot contradict it. */
litryn_result litryn_authored_strong_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);
litryn_result litryn_authored_emphasis_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);
litryn_result litryn_authored_strike_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);
litryn_result litryn_authored_superscript_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);
litryn_result litryn_authored_subscript_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

litryn_result litryn_authored_paragraph_break_plan_create(
    litryn_allocator allocator, const litryn_authored_paragraph_break_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Private deletion staging. The editing layer certifies old/surviving grapheme
 * boundaries; core remains independent of Unicode segmentation. Domain proof
 * is temporary value metadata and never retained by a plan. */
typedef struct litryn_authored_delete_domain
{
    size_t start, end;
    /* Hidden source bytes remain in the validated domain, outside its scalar stream. */
    size_t suppressed_prefix, suppressed_suffix;
    bool first, last;
    /* Optional borrowed whole-Paragraph projection for fixed-format leaf editing. */
    const litryn_authored_profile_projection *projection;
} litryn_authored_delete_domain;

litryn_result litryn_authored_delete_domain_query(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    litryn_authored_delete_domain *out_domain, litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Placement/trivia proof only, independent of Paragraph Text topology. No
 * projection is acquired. Does not grant Unicode or editing permission by itself. */
litryn_result
litryn_authored_paragraph_body_edges_query(const litryn_authored_paragraph_text_request *request,
                                           bool *out_first, bool *out_last,
                                           litryn_authored_edit_capability *out_capability,
                                           litryn_authored_edit_measurement *out_measurement);

/* Operation-local owned projection; callers destroy projection exactly once.
 * The result/source association is checked at acquisition, never cached. A null
 * Text requests whole-Paragraph boundary facts for unchanged-neighbor validation;
 * it grants no leaf edit and leaves leaf-specific fields unset. */
typedef struct litryn_authored_formatted_text
{
    litryn_authored_profile_projection *projection;
    litryn_authored_profile_block block;
    litryn_authored_origin paragraph, text;
    size_t context, visible_start, visible_end, leaf_start, leaf_end;
    litryn_authored_handle visible_start_text, visible_end_text;
    bool leaf_visible;
} litryn_authored_formatted_text;

litryn_result litryn_authored_formatted_text_query(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    litryn_authored_formatted_text *out_context, litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Visual join stages source planning and two owned current projections together.
 * On success the caller destroys both projections, including refusal. A returned
 * plan remains private until optional Unicode join validation succeeds. The source
 * stage independently proves ownership, scalar/atom and prospective source joins. */
litryn_result litryn_authored_paragraph_join_stage(
    litryn_allocator allocator, const litryn_authored_paragraph_join_request *request,
    litryn_authored_formatted_text out_sides[2], litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* One operation-local acquisition for a checked document range. Owns only
 * affected Paragraph projections and value coordinates; borrows the exact source,
 * syntax and authored association through destruction. No plan retains it. */
typedef struct litryn_authored_format_range litryn_authored_format_range;

typedef struct litryn_authored_format_range_request
{
    litryn_authored_paragraph_text_request first;
    litryn_authored_handle last_paragraph, last_text;
    /* Structural roles use the corresponding body owner whole-origin edge;
     * its Text handle is unused. No role grants source-envelope permission. */
    litryn_authored_selection_role roles[2];
} litryn_authored_format_range_request;

litryn_result litryn_authored_format_range_create(
    litryn_allocator allocator, const litryn_authored_format_range_request *request,
    litryn_authored_format_range **out_range, litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);
/* Scoped Text/Text acquisition; exact Content children and endpoint ownership are proved. */
/* Deletion across the paragraphs of a \block's, a \format's or a fixed wrapper's body (`\strong`,
 * `\emph`, `\strike` holding a blank line), transparent flow in one root Paragraph: a join across a
 * blank line or a range over several of its paragraphs (deleted as written, never merging two
 * spaces, exposing an edge space or emptying an inline scope), all of one Text's text in a wrapper
 * holding a break, or whole paragraphs among others, which leave one persistent `\blankline{}`
 * (refused in an inline scope, where it takes no caret). With the request's replacement, a range
 * across a blank line of such a flow is replaced by that typed text, encoded as typing writes it,
 * the caret after it. The Unicode seams are the caller's to prove. *out_applies is false, with
 * nothing planned, for any other range: the format range plans those. */
litryn_result litryn_authored_flow_delete_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_handle last_text, litryn_authored_content_scope scope, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Deletion of a range in one paragraph's flow holding inline objects (LANGUAGE_12 §5): Texts and
 * whole `\group`s set in their line between its ends, each end a cut of a Text or an object's
 * edge. Deleted as written in one edit; where that would leave two collapsing spaces, or a space at
 * the paragraph's edge, the deletion takes the space after the range (before it at the end). An
 * object alone in its paragraph stays (Source removes it). *out_applies is false, with nothing
 * planned, for a range holding no whole inline object: the other planners plan those. */
litryn_result litryn_authored_anchored_delete_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_content_scope scope, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Typing at an inline object's end (LANGUAGE_12 §5) where no Text is beside it, as after an object
 * last in its paragraph or before one first in it: the typed text is written at that end of its
 * construct (request->target, its selection that end, collapsed), so it is a Text there, encoded
 * as typing writes it, the caret after it. Refused where the typed text would join the source
 * beside it (a body or literal opener after the construct, a comment opened at a line's start). */
litryn_result litryn_authored_anchored_type_plan(litryn_allocator allocator,
                                                 const litryn_authored_text_edit_request *request,
                                                 litryn_authored_content_scope scope,
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement);

/* Collapsed Backspace at the start of such a flow's paragraph, or Delete at its end: a join with
 * the neighbouring paragraph across their blank line (litryn_authored_flow_delete_plan's policy),
 * wherever in the flow's scopes it stands (first or last in a wrapper's body, or in a wrapper
 * beside the caret's Text), or removal of an empty paragraph's `\blankline{}` there. *out_applies
 * is false for any other caret. */
litryn_result litryn_authored_flow_join_plan(litryn_allocator allocator,
                                             const litryn_authored_text_edit_request *request,
                                             litryn_authored_content_scope scope, bool backward,
                                             bool *out_applies,
                                             litryn_authored_text_edit_plan **out_plan,
                                             litryn_authored_edit_disposition *out_disposition,
                                             litryn_authored_edit_capability *out_capability,
                                             litryn_authored_edit_measurement *out_measurement);

/* Collapsed Backspace or Delete on an empty paragraph's `\blankline{}` in a \block's body: the
 * marker and the blank line towards the neighbouring paragraph go. *out_applies is false when
 * the marker is not in such a flow or has no paragraph on that side. */
litryn_result litryn_authored_flow_blank_plan(litryn_allocator allocator,
                                              const litryn_authored_text_edit_request *request,
                                              litryn_authored_content_scope scope, bool backward,
                                              bool *out_applies,
                                              litryn_authored_text_edit_plan **out_plan,
                                              litryn_authored_edit_disposition *out_disposition,
                                              litryn_authored_edit_capability *out_capability,
                                              litryn_authored_edit_measurement *out_measurement);

/* A deletion that would leave a heading, a list item, a caption or a table cell with no text:
 * refused (UNSUPPORTED_EMPTY_BLOCK), except a written `\cell(…){…}`, emptied to `{}`. *out_applies
 * is false when text stays or the text is in no such container. */
litryn_result litryn_authored_container_delete_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_handle last_text, litryn_authored_content_scope scope, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Whether source positions `start` and `end` of `content` stand in different cells of one table
 * or in a cell and outside its table (LANGUAGE_12 §8): a refused edit between them crossed a cell's
 * edge. A cell is a written `\cell(…){…}`, or a bare cell, the part of its row between `|`s.
 * Inspected only for a refusal; bounded by the tree's depth and a binary search per level. */
litryn_result litryn_authored_cell_boundary(const litryn_authored_result *result,
                                            litryn_authored_handle content, size_t start,
                                            size_t end, bool *out_crosses);

/* Whether source positions `start` and `end` of `content` both stand in one cell of a table (a
 * written `\cell(…){…}`, or a bare cell between its row's `|`s). Bounded as
 * litryn_authored_cell_boundary. */
litryn_result litryn_authored_same_cell(const litryn_authored_result *result,
                                        litryn_authored_handle content, size_t start, size_t end,
                                        bool *out_same);

litryn_result litryn_authored_content_format_range_create(
    litryn_allocator, const litryn_authored_text_edit_request *, litryn_authored_handle last_text,
    litryn_authored_content_scope, litryn_authored_format_range **,
    litryn_authored_edit_capability *, litryn_authored_edit_measurement *);
void litryn_authored_format_range_destroy(litryn_authored_format_range *range);
size_t litryn_authored_format_range_count(const litryn_authored_format_range *range);
/* Borrowed projection and clipped endpoint coordinates, valid until destruction.
 * Empty endpoint slices have start == end and still require full Unicode validation. */
litryn_result
litryn_authored_format_range_paragraph(const litryn_authored_format_range *range, size_t index,
                                       const litryn_authored_formatted_text **out_context,
                                       size_t *out_start, size_t *out_end);
/* One shared ON/OFF implementation; source validation is independent of the
 * optional action's whole-Paragraph Unicode endpoint policy. */
litryn_result litryn_authored_format_range_plan(litryn_allocator allocator,
                                                const litryn_authored_format_range *range,
                                                litryn_authored_wrapper_kind kind,
                                                litryn_authored_edit_wrapper_state state,
                                                litryn_authored_text_edit_plan **out_plan,
                                                litryn_authored_edit_disposition *out_disposition,
                                                litryn_authored_edit_capability *out_capability,
                                                litryn_authored_edit_measurement *out_measurement);

/* Apply an explicit named Style to proved Text intervals. The source planner
 * validates only the bounded symbol spelling; the calling semantic owner must
 * establish that this style exists in the current publishing graph. Existing
 * wrappers, comments and bytes remain intact. No arbitrary source header input.
 * The returned plan owns its copied spelling and carries normal source evidence. */
litryn_result litryn_authored_named_style_range_plan(
    litryn_allocator, const litryn_authored_format_range *, const unsigned char *name,
    size_t length, litryn_authored_text_edit_plan **, litryn_authored_edit_disposition *,
    litryn_authored_edit_capability *, litryn_authored_edit_measurement *);

/* Existing scope discovery is not authority. This acquisition proves that the
 * exact clean Style and its single inline paragraph flow lie within the supplied outer
 * Content. A null Style acquires a new-scope range. The resulting range retains
 * the proved symbol origin for replacement by the paragraph-style planner.
 * Such a replacement range permits read-only Unicode certification, but other
 * mutating range planners reject it without touching their outputs. */
litryn_result litryn_authored_paragraph_style_range_create(
    litryn_allocator, const litryn_authored_text_edit_request *, litryn_authored_handle last_text,
    litryn_authored_content_scope, litryn_authored_handle style, litryn_authored_format_range **,
    litryn_authored_edit_capability *, litryn_authored_edit_measurement *);

/* Apply a single explicit paragraph scope around one fully selected, proved
 * authored Paragraph. Retains its wrappers/comments and the selected bytes.
 * Partial, multi-paragraph and structural selections refuse; native semantic
 * callers must also prove one complete current paragraph and a declared style.
 * A proved existing scope replaces only its symbol, never implicitly nests. */
litryn_result litryn_authored_paragraph_style_range_plan(
    litryn_allocator, const litryn_authored_format_range *, const unsigned char *name,
    size_t length, litryn_authored_text_edit_plan **, litryn_authored_edit_disposition *,
    litryn_authored_edit_capability *, litryn_authored_edit_measurement *);

/* Private paragraph header staging. The schema owner supplies checked header
 * edits or a new Style opening. This owner independently proves current source,
 * complete paragraph containment, header bounds, and reversible plan storage. */
typedef struct litryn_authored_paragraph_header
{
    litryn_source_edit edits[2];
    size_t count;
    const unsigned char *opening;
    size_t opening_length;
} litryn_authored_paragraph_header;

litryn_authored_handle litryn_authored_paragraph_scope(const litryn_authored_format_range *);
litryn_result litryn_authored_paragraph_header_range_plan(litryn_allocator,
                                                          const litryn_authored_format_range *,
                                                          const litryn_authored_paragraph_header *,
                                                          litryn_authored_text_edit_plan **,
                                                          litryn_authored_edit_disposition *,
                                                          litryn_authored_edit_capability *,
                                                          litryn_authored_edit_measurement *);

/* Exact nonempty Text-endpoint replacement within one projected Paragraph.
 * Shares the acquired source/ownership facts, literal encoder and owned finalizer.
 * Inherits the first selected content's scope path; never clears via a marker. */
litryn_result litryn_authored_range_replace_plan(litryn_allocator allocator,
                                                 const litryn_authored_format_range *range,
                                                 const void *replacement, size_t replacement_length,
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement);

/* Checked deletion in one Paragraph or across a proved document interval of
 * supported Paragraphs and markers. The action supplies full-domain endpoints
 * and stateful survivor validation. Source planning independently proves scope,
 * atom/separator ownership and prospective grammar; no planner commits source.
 * Document deletion emits no bounded presentation certificate. */
litryn_result litryn_authored_range_delete_plan(litryn_allocator allocator,
                                                const litryn_authored_format_range *range,
                                                litryn_authored_text_edit_plan **out_plan,
                                                litryn_authored_edit_disposition *out_disposition,
                                                litryn_authored_edit_capability *out_capability,
                                                litryn_authored_edit_measurement *out_measurement);

/* A checked Text-to-Text range within/across supported Paragraphs becomes one
 * Paragraph boundary in one batch. Document ranges reuse splice facts and remove
 * selected interior Paragraphs/markers without bounded publication evidence.
 * Retained marks/separator units survive independently on each side; the result
 * targets right content start or its canonical vacancy. No deletion-survivor proof. */
litryn_result litryn_authored_range_paragraph_break_plan(
    litryn_allocator allocator, const litryn_authored_format_range *range,
    litryn_authored_edit_line_ending ending, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Collapsed discovery only: resolve one entire grapheme in the same checked
 * Paragraph projection. The returned context BORROWS current->projection; it
 * transfers no ownership and must not be destroyed separately. Range endpoint
 * permission is unchanged. Errors/refusals preserve context and Text outputs. */
litryn_result litryn_authored_formatted_deletion_owner(
    const litryn_authored_formatted_text *current, size_t start, size_t end,
    litryn_authored_formatted_text *out_context, litryn_authored_handle *out_text,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Payload-free forced inline break in a direct ordinary sole-Text Paragraph.
 * Both sides of a visible same-Text ordinary separator preserve its unit through
 * explicit spelling. Complex hidden-formatting insertion remains unsupported. */
litryn_result litryn_authored_line_break_plan_create(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

typedef enum litryn_authored_delete_kind
{
    LITRYN_AUTHORED_DELETE_GRAPHEME = 0,
    LITRYN_AUTHORED_DELETE_SELECTION
} litryn_authored_delete_kind;

/* Wraps existing empty replacement and finalizes BOTH collapsed affinities before
 * publication. Coordinate is the planner's encoded retained-prefix seam, never
 * an offset guessed by the editing layer. no_op retains the supplied caret.
 * GRAPHEME requires authentic collapsed discovery; SELECTION requires authentic
 * range validation and survivor checking on the same current domain. SELECTION
 * cannot use no-op routes. Both may mark the same finalized ordinary DELETE
 * evidence; certification still requires canonical one-owner correspondence.
 * HardBreak and fixed-format content use the same structural publication proof;
 * clearing and wider canonical regions remain separate. */
litryn_result litryn_authored_delete_plan_create(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    litryn_authored_delete_kind kind, bool no_op, bool retained_prefix,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Requires authentic same-leaf Unicode discovery or range validation and survivor
 * checking over the acquired whole Paragraph projection. Borrows the current
 * source/result and owner/Text association. Owns component plans until final
 * staging and measurement merging succeed; failures destroy them. A successful
 * populated-Paragraph plan may carry common DELETE evidence, never projection
 * pointers. The caller owns the returned plan; clearing stays separate. */
litryn_result litryn_authored_formatted_delete_stage(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    bool retained_prefix, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Complete visible Paragraph clearing has endpoint evidence, not a same-Text
 * source selection. Borrow all associated snapshots through this call. The core
 * independently validates canonical ownership/coverage and chooses the envelope.
 * Caller supplies authentic whole-projection Unicode validation. On success the
 * caller owns the detached byte plan; operational failure preserves every output. */
typedef struct litryn_authored_paragraph_clear_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle paragraph;
    litryn_authored_edit_caret endpoints[2];
} litryn_authored_paragraph_clear_request;

litryn_result litryn_authored_paragraph_clear_all_stage(
    litryn_allocator allocator, const litryn_authored_paragraph_clear_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Ordinary Paragraph to marker staging. Caller supplies the complete visible
 * selection of its sole supported leaf (direct or fixed-format), certified by
 * authentic whole-domain Unicode discovery or range validation.
 * Revalidates ownership/extent and source boundaries, without segmenting or granting
 * cross-owner clearing. Requires NULL/zero payload. */
litryn_result litryn_authored_paragraph_clear_stage(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Structural staging only: the editing adapter must validate each returned
 * non-null Text through outward Unicode discovery before publishing this plan.
 * The two sides are immediate surviving siblings, never display-nearest owners.
 * On success with a plan, the caller owns both side projections. On refusal or
 * operational failure, staging releases them and leaves out_sides unchanged. */
typedef struct litryn_authored_correction_side
{
    litryn_authored_handle text;
    litryn_authored_delete_domain domain;
    /* Owned until adapter validation completes; domain only borrows this. */
    litryn_authored_profile_projection *projection;
} litryn_authored_correction_side;

typedef enum litryn_authored_correction_direction
{
    LITRYN_AUTHORED_CORRECTION_BACKWARD = 0,
    LITRYN_AUTHORED_CORRECTION_FORWARD
} litryn_authored_correction_direction;

/* Optional initiating Text for marker removal after authentic outward EDGE
 * discovery. The stage proves this is the immediate surviving sibling and
 * finalizes its mapped content-side boundary instead of marker preferences. */
typedef struct litryn_authored_correction_text
{
    litryn_authored_handle paragraph;
    litryn_authored_handle text;
    size_t position;
} litryn_authored_correction_text;

litryn_result litryn_authored_paragraph_correction_stage(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_correction_direction direction,
    const litryn_authored_correction_text *retained_text,
    litryn_authored_correction_side out_sides[2], litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Shared scoped finalization value queries; no planner implementation storage escapes. */
litryn_result litryn_edit_include_edit_measurement(litryn_authored_edit_measurement *measurement,
                                                   litryn_authored_edit_measurement included);
/* Read-only current origin query; no planner implementation storage escapes. */
litryn_result litryn_edit_node_whole(const litryn_authored_result *result,
                                     litryn_authored_handle node, litryn_authored_origin *out);

litryn_result litryn_edit_content_interior(const litryn_authored_text_edit_request *,
                                           litryn_authored_content_scope, size_t *, size_t *,
                                           litryn_authored_edit_measurement *,
                                           litryn_authored_edit_capability *);
#endif
