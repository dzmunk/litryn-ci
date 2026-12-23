#ifndef LITRYN_AUTHORED_EDIT_H
#define LITRYN_AUTHORED_EDIT_H

#include "authored_plan.h"
#include "authored_profile.h"
#include "litryn/vector.h"

/* Private authored-edit command contract. Handles are valid only in request.result;
 * the returned caret is a current/new source coordinate, never a persistent
 * anchor or a semantic handle for the next result. */
typedef enum litryn_authored_edit_target_kind
{
    LITRYN_AUTHORED_EDIT_TEXT,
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
    /* Format only, windowed: what stands in the text beside plain text (code, a \\ref, a field, a
     * note's mark, maths, an object, source with a problem) is a piece of it
     * (litryn_authored_profile_request.pieces), inside the window too; unset, it refuses there. */
    bool pieces;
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

/* Current body proof shared by direct markers of one publication. The
 * caller still proves each marker's identity, spelling and membership. */
litryn_result litryn_edit_marker_scope(const litryn_authored_text_edit_request *request,
                                       litryn_authored_content_scope scope, size_t *start,
                                       size_t *end, litryn_authored_edit_capability *capability,
                                       litryn_authored_edit_measurement *work);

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

/* Whether a plan keeps every comment as it is: a comment ends with its line (FRONTEND "Comments and
 * Lua"), so the byte after it stays a line ending or the source's end. A plan writing text onto
 * a comment's line, or joining the next line's text to it, would change the comment; planners
 * check the openers (litryn_edit_comment_join), this the ends. */
litryn_result litryn_authored_plan_keeps_comments(const litryn_authored_text_edit_plan *,
                                                  const litryn_source *, const litryn_syntax_tree *,
                                                  bool *kept);

/* How a selection [start, end) of a paragraph's text meets its comment lines (a comment opens
 * only as a line's first text and ends with its line, FRONTEND "Comments and Lua"). WHOLE: each
 * comment it touches lies inside it with the line endings before and after it, and it holds
 * text too, so the comment goes with that text. SPACE: it holds only whitespace and such whole
 * comment lines, the one space their line endings read as (EDITING "Comment lines in text").
 * PARTIAL: it holds part of a comment's line, its opener or a line ending beside it without the
 * comment. */
typedef enum litryn_edit_comment_cover
{
    LITRYN_EDIT_COMMENTS_NONE = 0,
    LITRYN_EDIT_COMMENTS_WHOLE,
    LITRYN_EDIT_COMMENTS_SPACE,
    LITRYN_EDIT_COMMENTS_PARTIAL
} litryn_edit_comment_cover;

litryn_result litryn_edit_comment_cover_of(const litryn_source *source, litryn_u64 revision,
                                           const litryn_syntax_tree *syntax, size_t start,
                                           size_t end, bool space_only,
                                           litryn_edit_comment_cover *out,
                                           litryn_authored_edit_measurement *measurement);

/* Deleting the one space a paragraph's comment lines read as (request->selection holds only
 * whitespace and whole comment lines, litryn_edit_comment_cover_of SPACE): the texts on either
 * side join, as without the comment, and the comment lines keep their bytes on lines of their
 * own, moved past the word the join makes into the whitespace after it (or, where none follows
 * in the same text or the paragraph's end, before it into the whitespace before it or the
 * paragraph's start). The comment's bytes are never rewritten: the words move. Refuses with
 * boundary trivia where neither side has such a place. */
litryn_result litryn_authored_comment_space_plan(litryn_allocator,
                                                 const litryn_authored_text_edit_request *,
                                                 const litryn_authored_content_scope *,
                                                 litryn_authored_text_edit_plan **,
                                                 litryn_authored_edit_disposition *,
                                                 litryn_authored_edit_capability *,
                                                 litryn_authored_edit_measurement *);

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
 * A slot is a current child boundary of request->content_scope's Content (required: the session
 * names it); a position query must match its canonical content-side insertion position exactly.
 * A paragraph start in a whitespace-only body or a body of direct free anchors has one
 * canonical slot, before the whitespace or immediately after the final anchor.
 * Outputs are atomic. */
typedef struct litryn_authored_paragraph_gap
{
    litryn_authored_handle body, left, right;
    size_t start, end, position, slot, slot_count;
} litryn_authored_paragraph_gap;

litryn_result litryn_authored_paragraph_gap_query(
    const litryn_authored_text_edit_request *request, bool by_position, size_t key,
    litryn_authored_paragraph_gap *out_gap, litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* The free anchors standing at *cursor among `content`'s children, or its paragraphs', which take
 * no room: *cursor moves past the last of them, each with only blank bytes before it, that ends by
 * `end`. */
litryn_result litryn_authored_free_run(const litryn_authored_text_edit_request *,
                                       litryn_authored_handle content, size_t end, size_t *cursor,
                                       litryn_authored_edit_measurement *);

/* The free anchors standing before `at` in `content`, on lines of their own: *from, the start of
 * the first, `at` with none. They take no room, so what stands at `at` is as far from what is
 * written before it as the first of them is. */
litryn_result litryn_authored_free_before(const litryn_authored_text_edit_request *,
                                          litryn_authored_handle content, size_t at, size_t *from,
                                          litryn_authored_edit_measurement *);

/* Explicit supplied-Content query. Uses the same canonical gap/trivia predicate
 * as the root editor, with the checked BODY interior and scoped work limits. */
litryn_result litryn_authored_content_gap_query(const litryn_authored_text_edit_request *,
                                                litryn_authored_content_scope, size_t slot,
                                                litryn_authored_paragraph_gap *,
                                                litryn_authored_edit_capability *,
                                                litryn_authored_edit_measurement *);

/* Only BLANKLINE and PARAGRAPH_START targets in request->content_scope's Content (required)
 * are accepted. A NULL replacement
 * requires zero length for both intentions. Enter otherwise ignores payload
 * contents; literal input requires nonempty valid replacement text. Invalid
 * arguments preserve every output; well-formed unsupported input publishes the
 * normal capability result. */
litryn_result litryn_authored_paragraph_position_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request, bool enter,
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

/* Test hook: a paragraph's displayed text and formatting under one checked supplied Content
 * (scope required), as the session's planners acquire it inside the editing modules, which
 * tests cannot include. */
litryn_result litryn_authored_formatted_text_query(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    const litryn_authored_content_scope *scope, litryn_authored_formatted_text *out_context,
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

/* Scoped Text/Text acquisition; exact Content children and endpoint ownership are proved. */
/* Deletion across the paragraphs of a \block's, a \format's or a fixed wrapper's body (`\strong`,
 * `\emph`, `\strike` holding a blank line), transparent flow in one root Paragraph: a join across a
 * blank line or a range over several of its paragraphs (deleted as written, never merging two
 * spaces, exposing an edge space or emptying an inline scope), all of one Text's text in a wrapper
 * holding a break, or whole paragraphs among others, which leave one persistent `\blankline`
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

/* Deletion of a range in one paragraph's flow holding inline objects (LANGUAGE §5): Texts and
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

/* Enter over such a range (EDITING "Enter in a heading or a list item"): the range goes
 * and the paragraph breaks where it stood, in a paragraph of a story's or a block's flow; in a
 * heading's or an item's own text the range goes and that text's rule applies there
 * (litryn_authored_container_break_plan's). Over a range in another call's text, in a paragraph's
 * fixed scope, or over all of its paragraph, refused (STRUCTURED_BOUNDARY). *out_applies as the
 * deletion's. */
litryn_result litryn_authored_anchored_break_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Typing at an inline object's end (LANGUAGE §5) where no Text is beside it, as after an object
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

/* An inline object's end (LANGUAGE §5) that is its paragraph's: the construct,
 * request->target, a child of a paragraph of `scope`'s Content, last in it with the caret at its
 * end, or first with the caret at its start. *out_position is that paragraph's end or start;
 * *out_applies is false for any other end. */
litryn_result litryn_authored_anchored_edge(const litryn_authored_text_edit_request *request,
                                            litryn_authored_content_scope scope, bool *out_applies,
                                            size_t *out_position,
                                            litryn_authored_edit_measurement *work);

/* Enter at such an end (litryn_authored_anchored_edge) where no Text is beside it: a new empty
 * paragraph after, or before, that paragraph, as Enter at a Text's edge there writes it.
 * *out_applies is false for any other end. */
litryn_result litryn_authored_anchored_enter_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_content_scope scope, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Backspace at such a start or Delete at such an end (a join from an object's edge): the
 * paragraph joins the one before or after as from a Text's edge there, an empty one beside goes,
 * and the caret stays at the object's edge. *out_applies is false for any other end. */
litryn_result litryn_authored_anchored_join_plan(litryn_allocator allocator,
                                                 const litryn_authored_text_edit_request *input,
                                                 litryn_authored_content_scope scope,
                                                 bool *out_applies,
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement);

/* Collapsed Backspace at the start of such a flow's paragraph, or Delete at its end: a join with
 * the neighbouring paragraph across their blank line (litryn_authored_flow_delete_plan's policy),
 * wherever in the flow's scopes it stands (first or last in a wrapper's body, or in a wrapper
 * beside the caret's Text), or removal of an empty paragraph's `\blankline` there. *out_applies
 * is false for any other caret. */
litryn_result litryn_authored_flow_join_plan(litryn_allocator allocator,
                                             const litryn_authored_text_edit_request *request,
                                             litryn_authored_content_scope scope, bool backward,
                                             bool *out_applies,
                                             litryn_authored_text_edit_plan **out_plan,
                                             litryn_authored_edit_disposition *out_disposition,
                                             litryn_authored_edit_capability *out_capability,
                                             litryn_authored_edit_measurement *out_measurement);

/* Collapsed Backspace or Delete on an empty paragraph's `\blankline` in a \block's body: the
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

/* A deletion that leaves a heading, a list item, a caption or a table cell with no text: its body
 * is emptied to `{}`, a bare cell's text to `\cell{}` (LANGUAGE "Empty blocks"). *out_applies is
 * false when text stays or the text is in no such container. */
litryn_result litryn_authored_container_delete_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_handle last_text, litryn_authored_content_scope scope, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Enter at a caret or over a selection in one Text of a heading's or a list item's own text, or
 * on an empty item's caret line (a gap) (EDITING "Enter in a heading or a list item"): the
 * text after the cut becomes the next ordinary paragraph (a heading) or the next item (an item),
 * the fixed scopes and spans it is in closed and reopened with their own bytes; at the text's end
 * an empty paragraph or item follows, at its start one precedes; an empty item ends its list.
 * *out_applies is false when the edit is in no such text, for the other planners. */
litryn_result litryn_authored_container_break_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Backspace (`forward` false) or Delete at a caret where Enter's split of a heading or an item
 * joins back (EDITING "Enter in a heading or a list item"): at an item's text's start it
 * joins the item before, at its end the item after; at the start of the ordinary paragraph after a
 * heading, or at the heading's text's end, the paragraph joins the heading; Backspace on an empty
 * item's caret line removes it (the first item of its list ends the list there, as Enter does).
 * *out_applies is false elsewhere, for the other planners. */
litryn_result litryn_authored_container_join_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending, bool forward,
    bool *out_applies, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Backspace (`forward` false) or Delete at a caret where a paragraph joins across a \\block's or
 * \\quote's edge (EDITING "Joins"): at the block's first text, or the end of the text before it,
 * that first paragraph joins the text before; at the start of the text after it, or its last
 * text's end, that text joins its last paragraph; an empty paragraph at that edge goes instead.
 * *out_applies is false elsewhere, for the other planners. */
litryn_result litryn_authored_block_join_plan(litryn_allocator allocator,
                                              const litryn_authored_text_edit_request *request,
                                              litryn_authored_content_scope scope,
                                              litryn_authored_edit_line_ending ending, bool forward,
                                              bool *out_applies,
                                              litryn_authored_text_edit_plan **out_plan,
                                              litryn_authored_edit_disposition *out_disposition,
                                              litryn_authored_edit_capability *out_capability,
                                              litryn_authored_edit_measurement *out_measurement);

/* Whether source positions `start` and `end` of `content` stand in different cells of one table
 * or in a cell and outside its table (LANGUAGE §8): a refused edit between them crossed a cell's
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

/* A call and the body of its a source position stands in. */
typedef struct litryn_authored_held_body
{
    litryn_authored_handle call, body;
} litryn_authored_held_body;

/* The calls in whose bodies source position `at` of `content` stands, outermost first, appended to
 * `out` (litryn_authored_held_body). */
litryn_result litryn_authored_held_bodies(const litryn_authored_result *result,
                                          litryn_authored_handle content, size_t at,
                                          litryn_vector *out);

/* The call of no built-in form in whose body the paragraph at source position `at` of `content`
 * stands, looking through the inline forms round it (a mark, a \\format, a \\link); null when it
 * stands in other text. `held` receives the bodies round it. */
litryn_result litryn_authored_command_body(const litryn_authored_result *result,
                                           litryn_authored_handle content, size_t at,
                                           litryn_vector *held, litryn_authored_handle *out_call);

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

/* The selected text's source bytes a mark shows on, as the evaluated text reads it (a named
 * style's, a property's, a wrapper's): ascending, disjoint [start, end) pairs, `count` of them.
 * `on` is the mark an override writes. */
typedef struct litryn_authored_format_shown
{
    const size_t *ranges;
    size_t count;
    bool on;
} litryn_authored_format_shown;

/* A mark set or cleared where the wrappers alone cannot (a style's, a property's own mark): each
 * selected fragment whose mark differs from `shown->on` is wrapped, innermost, in the kind's
 * wrapper to set it, or in a `\\format` of its one property to clear it (`font-weight: 400`,
 * `italic: false`, `underline: false`, `strike: false`), which wins over every scope around it.
 * Fragments already showing the mark asked for are left alone. */
litryn_result litryn_authored_format_override_range_plan(
    litryn_allocator, const litryn_authored_format_range *, litryn_authored_wrapper_kind,
    const litryn_authored_format_shown *, litryn_authored_text_edit_plan **,
    litryn_authored_edit_disposition *, litryn_authored_edit_capability *,
    litryn_authored_edit_measurement *);

/* Apply an explicit named Style to proved Text intervals. The source planner
 * validates only the bounded symbol spelling; the calling semantic owner must
 * establish that this style exists in the current publishing graph. Existing
 * wrappers, comments and bytes remain intact. No arbitrary source header input.
 * The returned plan owns its copied spelling and carries normal source evidence. */
litryn_result litryn_authored_named_style_range_plan(
    litryn_allocator, const litryn_authored_format_range *, const unsigned char *name,
    size_t length, litryn_authored_text_edit_plan **, litryn_authored_edit_disposition *,
    litryn_authored_edit_capability *, litryn_authored_edit_measurement *);

/* A `\\format` of the caller's options, written as source spells them (`font-size: 14pt`),
 * round proved Text intervals as a named style's is. The planner checks only that they are one
 * line of balanced parentheses without braces; the calling owner proves them a text property's
 * and that the result parses. */
litryn_result litryn_authored_options_format_range_plan(
    litryn_allocator, const litryn_authored_format_range *, const unsigned char *options,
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
 * complete paragraph containment, header bounds, and reversible plan storage. A
 * \\block whose last option goes, goes with it (litryn_authored_call_unwrap). */
typedef struct litryn_authored_paragraph_header
{
    litryn_source_edit edits[2];
    size_t count;
    const unsigned char *opening;
    size_t opening_length;
    bool within; /* The opening written round the paragraph inside its own scope, not round it. */
} litryn_authored_paragraph_header;

litryn_authored_handle litryn_authored_paragraph_scope(const litryn_authored_format_range *);
/* The bytes the one paragraph of `range` stands in, as a scope written round it and its
 * neighbours would hold them: its own scope whole when it has one, else its paragraph up to the
 * spaces and line endings that end its last line (*out_comment when a comment ends it, so a
 * closer written there goes on a line of its own). Read only; grants no edit authority. */
litryn_result litryn_authored_paragraph_extent(const litryn_authored_format_range *,
                                               size_t *out_start, size_t *out_end,
                                               bool *out_comment);
/* The bytes a call stands in and those between its body's braces: *out_own false, and neither set,
 * for a call of another file or one without a body written so. */
litryn_result litryn_authored_call_extent(const litryn_authored_text_edit_request *,
                                          litryn_authored_handle call, size_t whole[2],
                                          size_t body[2], bool *out_own);
/* A \\block without options giving way to what it holds: the removals round its body's text, the
 * spaces and line endings at that body's edges gone with its braces, or the call whole where the
 * body holds nothing; *out_count zero where the call stands in a line of text or beside one, which
 * it keeps its paragraph apart from. *out_alone: only spaces, line endings and the free anchors
 * before it stand between it and the braces round it. Read only. */
litryn_result litryn_authored_call_unwrap(const litryn_authored_text_edit_request *,
                                          litryn_authored_handle call, litryn_source_edit edits[2],
                                          size_t *out_count, bool *out_alone);

/* The first byte of the body of the construct whose header (its name or options, before its
 * body) holds the byte `at`: where a caret on a header line in Source reaches that construct's
 * text. SIZE_MAX when no header holds it. Read only. */
size_t litryn_authored_header_body(const litryn_syntax_tree *, size_t at);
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

/* The child of a single source's flow containing a position, or null. A shared
 * boundary takes the child beginning there. An edit still checks the full origin. */
litryn_result litryn_edit_range_flow_child(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t at,
                                           litryn_authored_handle *out, size_t *index,
                                           litryn_authored_edit_measurement *work);

litryn_result litryn_edit_content_interior(const litryn_authored_text_edit_request *,
                                           litryn_authored_content_scope, size_t *, size_t *,
                                           litryn_authored_edit_measurement *,
                                           litryn_authored_edit_capability *);

/* Typed text as typing writes it into prose: a line feed `\newline`, a space run touching a
 * horizontal neighbour (`left`, `right`) or a second space `\space`, syntax-bearing punctuation
 * escaped, a `|` too when `pipe` (a bare row's body). Sizes with destination NULL, adding the
 * width to *at; false on overflow. */
bool litryn_authored_edit_encode_typed(unsigned char *destination, size_t *at, const void *text,
                                       size_t length, bool left, bool right, bool pipe);

/* The empty option list that ends a command name where text would continue or attach to it
 * (LANGUAGE "Tokens"). Every atom the planners write ends with it there, and only there. */
#define LITRYN_EDIT_NAME_END "()"

/* Whether a command name written before `next` and `after` (source bytes, or -1 past the end)
 * needs LITRYN_EDIT_NAME_END to end it (LANGUAGE "Tokens"): a letter or digit would continue the
 * name, `(` attach options, `{` a body and `[` a literal group; a hyphen continues it once a letter
 * or digit stands after it, as typing may put one, and a dot with a letter after it makes a
 * qualified name. Before anything else (a space, a line end, a dot ending a sentence, other
 * punctuation, a closing brace or the end) the name ends by itself; a letter later written after
 * such a dot ends the name before the dot in the same edit (litryn_edit_command_join). The one
 * rule for every atom the editor writes (`\newline`, `\space`, `\tab`, `\blankline`,
 * `\page-number`, `\page-count`). */
bool litryn_edit_name_needs_end(int next, int after);

/* Drops the name end of each `\newline`, `\blankline`, `\space` and `\tab` written in `bytes`
 * (`*length` bytes, the source bytes `next` and `after` following them) where
 * litryn_edit_name_needs_end
 * says the name ends by itself. Only planner output and escaped literal text may be passed, so
 * every unescaped atom there is one a planner wrote. `*mark`, a position in `bytes`, moves with the
 * bytes after it. */
void litryn_edit_end_atoms(unsigned char *bytes, size_t *length, int next, int after, size_t *mark);

#endif
