#ifndef LITRYN_AUTHORED_EDIT_H
#define LITRYN_AUTHORED_EDIT_H

#include "authored_plan.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"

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

typedef enum litryn_authored_edit_line_ending
{
    LITRYN_AUTHORED_EDIT_LINE_LF = 0,
    LITRYN_AUTHORED_EDIT_LINE_CRLF,
    LITRYN_AUTHORED_EDIT_LINE_CR
} litryn_authored_edit_line_ending;

/* The Content that owns the typed text. The caller separately proves any forwarding permission.
 * Each query bounds the authored, syntax and fragment records separately and the bytes it reads. */
typedef struct litryn_authored_content_scope
{
    litryn_authored_handle content;
    size_t records;
    size_t bytes;
} litryn_authored_content_scope;

/* Handles belong to this authored result. Returned caret positions name source bytes. */
typedef struct litryn_authored_text_edit_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle target;
} litryn_authored_text_edit_request;

/* Read the Text in this Content. Operational errors leave outputs untouched. The
 * selection is supplied only for a capable Text. */
litryn_result litryn_authored_content_text_query(const litryn_authored_text_edit_request *request,
                                                 litryn_authored_content_scope scope,
                                                 litryn_authored_edit_selection *out_selection,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement);
/* Whether edit `index` of a complete prospective batch leaves `--` that opens a comment
 * (litryn_parser_comment_opens) as the first non-blank bytes of a line it touches: the line holding
 * its start, or one beginning inside its payload. Text held none there, so any found is new.
 * *before counts the opener's hyphens retained just before the edit (0 to 2); otherwise *after is
 * the opener's offset into the prospective bytes from the edit's start. In text read as code (the
 * root, a code-body owner's body) any hyphen pair the edit makes opens a comment; it is never
 * *shieldable, since not every run of hyphens has a spelling there. The paragraph planner
 * identifies an empty text body directly, since both braces belong to the enclosing command. */
litryn_result litryn_edit_comment_opener(const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         const litryn_source_edit *edits, size_t count,
                                         size_t index, bool empty_body, bool *found,
                                         bool *shieldable, size_t *before, size_t *after,
                                         litryn_authored_edit_measurement *work);

/* Whether what edit `index` writes ends with an atom or a script marker that would take a body,
 * other than a script's own whose marker it replaces. *retained gives the position of the opening
 * brace if kept from the source, SIZE_MAX otherwise. */
litryn_result litryn_edit_body_join(const litryn_source *source, const litryn_syntax_tree *syntax,
                                    const litryn_source_edit *edits, size_t count, size_t index,
                                    bool *takes, size_t *retained,
                                    litryn_authored_edit_measurement *work);

/* Where edit `index` of a complete prospective batch brings brackets to a retained command that has
 * no body, which takes them as its own (a literal group touches a command's name or options,
 * LANGUAGE "12. Rules"): *at, the command's end, where a backslash keeps them text; SIZE_MAX
 * where it does not. */
litryn_result litryn_edit_literal_join(const litryn_source *source,
                                       const litryn_syntax_tree *syntax,
                                       const litryn_source_edit *edits, size_t count, size_t index,
                                       size_t *at, litryn_authored_edit_measurement *work);

/* Shared private association check used by visual action routing before it can
 * delegate to a command-specific planner. */
litryn_result litryn_authored_edit_validate_state(const litryn_source *source,
                                                  const litryn_syntax_tree *syntax,
                                                  const litryn_authored_result *result,
                                                  litryn_source_id source_id,
                                                  litryn_u64 expected_revision,
                                                  size_t expected_length);

/* The free anchors standing at *cursor among `content`'s children, or its paragraphs', which take
 * no room: *cursor moves past the last of them, each with only blank bytes before it, that ends by
 * `end`. */
litryn_result litryn_authored_free_run(const litryn_authored_text_edit_request *,
                                       litryn_authored_handle content, size_t end, size_t *cursor,
                                       litryn_authored_edit_measurement *);
/* The first free anchor standing just before `at` in `content`, or `at` if there is none. */
litryn_result litryn_authored_free_before(const litryn_authored_text_edit_request *,
                                          litryn_authored_handle content, size_t at, size_t *from,
                                          litryn_authored_edit_measurement *);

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

/* The command a problem at byte `at` is about, by its first byte: the innermost that holds it and
 * stands in a body or at the file root, so what is wrong with a value is about the command whose
 * option takes it. Of a syntax problem `node` is the node it names, which tells the command left
 * open from one closed right before; LITRYN_SYNTAX_NONE for any other. SIZE_MAX for text no command
 * holds. Read only. */
size_t litryn_authored_command_about(const litryn_syntax_tree *, size_t node, size_t at);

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

/* Prove membership through the actual authored children of the supplied Content. */
litryn_result litryn_edit_scoped_owner(const litryn_authored_text_edit_request *,
                                       litryn_authored_content_scope,
                                       litryn_authored_edit_measurement *, bool *found);
/* The body after its opener, up to its closer, or to its end where a brace missing in it leaves it
 * none. A `marker` can stand beside a problem in another paragraph of it. */
litryn_result litryn_edit_content_interior(const litryn_authored_text_edit_request *,
                                           litryn_authored_content_scope, bool marker, size_t *,
                                           size_t *, litryn_authored_edit_measurement *,
                                           litryn_authored_edit_capability *);

/* A paragraph break in text typed at once: the character U+2029, which stays as it is until the
 * edit that types it parts the paragraph there (EDITING "Pasted text"). */
#define LITRYN_EDIT_PARAGRAPH_BREAK "\xE2\x80\xA9"
/* Whether one stands at `at` of the text. */
bool litryn_edit_break_at(const void *text, size_t length, size_t at);

/* A finished insertion of valid typed text can only extend an existing raw leaf. A false result
 * calls for the ordinary check on the planned revision. */
bool litryn_edit_stays_in_prose(const litryn_source *, const litryn_syntax_tree *,
                                const litryn_source_edit *);

/* Typed text as typing writes it into prose: a line feed `\newline`, a space run touching a
 * horizontal neighbour (`left`, `right`) or a break of a line or paragraph, or a second space,
 * `\space`, syntax-bearing punctuation escaped, a `|` too when `pipe` (a bare row's body). Sizes
 * with destination NULL, adding the width to *at; false on overflow. */
bool litryn_authored_edit_encode_typed(unsigned char *destination, size_t *at, const void *text,
                                       size_t length, bool left, bool right, bool pipe);

/* The empty option list that ends a command name where text would continue or attach to it
 * (LANGUAGE "Tokens"). Every atom the planners write ends with it there, and only there. */
#define LITRYN_EDIT_NAME_END "()"

/* The offset of a written atom's name end in a payload beginning with
 * that atom, or zero. Called before name ends are dropped. */
size_t litryn_edit_written_atom(const unsigned char *bytes, size_t length);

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

#endif
