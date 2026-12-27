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
    /* A \\row's, whose cells are written bare between `|`s, each one paragraph: no blank line parts
     * two there. */
    bool bare;
    /* Structure parted from [window_start, window_end] by a separator is left opaque
     * (litryn_authored_profile_request.windowed); unset, everything is projected. */
    bool windowed;
    /* The paragraph of [start, end] is wanted alone, whatever its structure: one far from it in a
     * long body is not read (litryn_authored_profile_request.bounded). A window is bounded. */
    bool bounded;
    size_t window_start, window_end;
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

/* Typing at an empty paragraph's marker (a BLANKLINE target) or in an empty body (a PARAGRAPH_START
 * one) of an explicit supplied Content. Scope proves ownership, not the caller's forward
 * permission. */
litryn_result litryn_authored_content_place_plan_create(
    litryn_allocator, const litryn_authored_text_edit_request *, litryn_authored_content_scope,
    litryn_authored_text_edit_plan **, litryn_authored_edit_disposition *,
    litryn_authored_edit_capability *, litryn_authored_edit_measurement *);

/* Whether a plan for `selection` keeps every comment outside it as it is: it deletes none, and as a
 * comment ends with its line (FRONTEND "Comments and Lua"), the byte after it stays a line ending
 * or the source's end. A plan writing text onto a comment's line, or joining the next line's text
 * to it, would change the comment; planners check the openers (litryn_edit_comment_join), this the
 * ends. */
litryn_result litryn_authored_plan_keeps_comments(const litryn_authored_text_edit_plan *,
                                                  const litryn_source *, const litryn_syntax_tree *,
                                                  litryn_authored_edit_selection selection,
                                                  bool *kept);

/* Whether edit `index` of a complete prospective batch leaves `--` that opens a comment
 * (litryn_parser_comment_opens) as the first non-blank bytes of a line it touches: the line holding
 * its start, or one beginning inside its payload. Text held none there, so any found is new.
 * *before counts the opener's hyphens retained just before the edit (0 to 2); otherwise *after is
 * the opener's offset into the prospective bytes from the edit's start. In text read as code (the
 * root, a code-body owner's body) any hyphen pair the edit makes opens a comment; it is never
 * *shieldable, since not every run of hyphens has a spelling there. */
litryn_result litryn_edit_comment_opener(const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         const litryn_authored_plan_edit *edits, size_t count,
                                         size_t index, bool *found, bool *shieldable,
                                         size_t *before, size_t *after,
                                         litryn_authored_edit_measurement *work);

/* Where edit `index` of a complete prospective batch brings brackets to a retained command that has
 * no body, which takes them as its own (a literal group touches a command's name or options,
 * LANGUAGE "12. Rules"): *at, the command's end, where a backslash keeps them text; SIZE_MAX
 * where it does not. */
litryn_result litryn_edit_literal_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const litryn_authored_plan_edit *edits, size_t count,
                                       size_t index, size_t *at,
                                       litryn_authored_edit_measurement *work);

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
/* The same where the caret of a story stands that holds nothing after them: a margin note is not
 * passed, which needs a line of text to stand beside. */
litryn_result litryn_authored_empty_story_caret(const litryn_authored_text_edit_request *,
                                                litryn_authored_handle content, size_t end,
                                                size_t *cursor, litryn_authored_edit_measurement *);

/* The free anchors standing before `at` in `content`, with `lines` those on lines of their own:
 * *from, the start of the first, `at` with none. They take no room, so what stands at `at` is as
 * far from what is written before it as the first of them is. */
litryn_result litryn_authored_free_before(const litryn_authored_text_edit_request *,
                                          litryn_authored_handle content, size_t at, bool lines,
                                          size_t *from, litryn_authored_edit_measurement *);

/* Explicit supplied-Content query. Uses the same canonical gap/trivia predicate
 * as the root editor, with the checked BODY interior and scoped work limits. */
litryn_result litryn_authored_content_gap_query(const litryn_authored_text_edit_request *,
                                                litryn_authored_content_scope, size_t slot,
                                                litryn_authored_paragraph_gap *,
                                                litryn_authored_edit_capability *,
                                                litryn_authored_edit_measurement *);

/* Only BLANKLINE and PARAGRAPH_START targets in request->content_scope's Content (required)
 * are accepted. Literal input requires nonempty valid replacement text. Invalid
 * arguments preserve every output; well-formed unsupported input publishes the
 * normal capability result. */
litryn_result litryn_authored_paragraph_position_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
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

/* Whether source positions `start` and `end` of `content` stand in different cells of one table
 * or in a cell and outside its table (LANGUAGE §8), whose texts never join. A cell is a written
 * `\cell(…){…}`, a bare cell, the part of its row between `|`s, or, here, the table's caption.
 * Bounded by the tree's depth and a binary search per level. */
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

/* Checked edits of the options of a paragraph's own scope, in the order of their places. A \\block
 * whose last option goes, goes with it (litryn_authored_call_unwrap). */
typedef struct litryn_authored_paragraph_header
{
    litryn_source_edit edits[2];
    size_t count;
} litryn_authored_paragraph_header;

/* The bytes a call stands in and those of its body (litryn_general_edit_call_body): *out_own false
 * for a call of another file and one without a body. */
litryn_result litryn_authored_call_extent(const litryn_authored_text_edit_request *,
                                          litryn_authored_handle call, size_t whole[2],
                                          size_t body[2], bool *out_own);
/* A \\block without options giving way to what it holds: the removals round its body's text, the
 * spaces and line endings at that body's edges gone with its braces, or the call whole where the
 * body holds nothing; *out_count zero where another paragraph's text stands right beside the call,
 * which it keeps its own apart from. *out_alone: nothing else stands in the body that holds it but
 * free anchors before it. Read only. */
litryn_result litryn_authored_call_unwrap(const litryn_authored_text_edit_request *,
                                          litryn_authored_handle call, litryn_source_edit edits[2],
                                          size_t *out_count, bool *out_alone);

/* The first byte of the body of the construct in whose header (its name or options, before its
 * body), or at whose end, the place `at` stands: where a caret on a header line in Source reaches
 * that construct's text. SIZE_MAX in no header, and in a text written in the options. Read only. */
size_t litryn_authored_header_body(const litryn_syntax_tree *, size_t at);

/* Shared scoped finalization value queries; no planner implementation storage escapes. */
litryn_result litryn_edit_include_edit_measurement(litryn_authored_edit_measurement *measurement,
                                                   litryn_authored_edit_measurement included);
/* Read-only current origin query; no planner implementation storage escapes. */
litryn_result litryn_edit_node_whole(const litryn_authored_result *result,
                                     litryn_authored_handle node, litryn_authored_origin *out);

/* The innermost Content holding a position in the session's file, including in
 * a book. Follows header and footer text through its binding and optional page key.
 * No edit authority. */
litryn_result litryn_edit_content_at(const litryn_authored_result *, size_t at,
                                     litryn_authored_handle *out);

/* The child of the session's file containing a position, or null. A shared
 * boundary takes the child beginning there. An edit still checks the full origin. */
litryn_result litryn_edit_flow_child(const litryn_authored_result *result,
                                     litryn_authored_handle owner, size_t at,
                                     litryn_authored_handle *out, size_t *index,
                                     litryn_authored_edit_measurement *work);

litryn_result litryn_edit_content_interior(const litryn_authored_text_edit_request *,
                                           litryn_authored_content_scope, size_t *, size_t *,
                                           litryn_authored_edit_measurement *,
                                           litryn_authored_edit_capability *);

/* A paragraph break in text typed at once: the character U+2029, which stays as it is until the
 * edit that types it parts the paragraph there (EDITING "Pasted text"). */
#define LITRYN_EDIT_PARAGRAPH_BREAK "\xE2\x80\xA9"
/* Whether one stands at `at` of the text. */
bool litryn_edit_break_at(const void *text, size_t length, size_t at);

/* Typed text as typing writes it into prose: a line feed `\newline`, a space run touching a
 * horizontal neighbour (`left`, `right`) or a break of a line or paragraph, or a second space,
 * `\space`, syntax-bearing punctuation escaped, a `|` too when `pipe` (a bare row's body). Sizes
 * with destination NULL, adding the width to *at; false on overflow. */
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
