#ifndef LITRYN_SYNTAX_H
#define LITRYN_SYNTAX_H

#include "litryn/lexer.h"

typedef struct litryn_syntax_tree litryn_syntax_tree;

/* Parse-local indexes only. Invalidated by successful replacement, even at the
 * same revision. Not handles, anchors, semantic IDs, or a serialized format. */
#define LITRYN_SYNTAX_NONE SIZE_MAX

typedef enum litryn_syntax_kind
{
    LITRYN_SYNTAX_SOURCE = 0,
    LITRYN_SYNTAX_CONTENT,
    LITRYN_SYNTAX_RAW_CONTENT,
    LITRYN_SYNTAX_BLANK_LINE,
    LITRYN_SYNTAX_PARAGRAPH,
    LITRYN_SYNTAX_SOFT_NEWLINE,
    LITRYN_SYNTAX_PROSE_ESCAPE,

    LITRYN_SYNTAX_EMPHASIS,
    LITRYN_SYNTAX_STRONG,
    LITRYN_SYNTAX_STRIKE,
    LITRYN_SYNTAX_UNDERLINE,

    LITRYN_SYNTAX_STANDALONE_CONSTRUCT,
    LITRYN_SYNTAX_CONSTRUCT,
    LITRYN_SYNTAX_NAME,
    LITRYN_SYNTAX_QUALIFIED_NAME,
    LITRYN_SYNTAX_ARGUMENTS,
    LITRYN_SYNTAX_POSITIONAL_ARGUMENT,
    LITRYN_SYNTAX_BINDING,
    LITRYN_SYNTAX_STRING,
    LITRYN_SYNTAX_INTEGER,
    LITRYN_SYNTAX_DECIMAL,
    LITRYN_SYNTAX_QUANTITY,
    LITRYN_SYNTAX_PERCENTAGE,
    LITRYN_SYNTAX_BOOLEAN,
    LITRYN_SYNTAX_NONE_VALUE,
    LITRYN_SYNTAX_COLOR, /* `#` and six hexadecimal digits. */
    LITRYN_SYNTAX_SYMBOL,

    LITRYN_SYNTAX_SEQUENCE,
    LITRYN_SYNTAX_RECORD,
    LITRYN_SYNTAX_GROUP,
    LITRYN_SYNTAX_UNARY,
    LITRYN_SYNTAX_BINARY,
    LITRYN_SYNTAX_TOKEN,
    LITRYN_SYNTAX_OPERATOR,
    LITRYN_SYNTAX_TRIVIA,
    LITRYN_SYNTAX_COMMENT,
    LITRYN_SYNTAX_MISSING,
    LITRYN_SYNTAX_ERROR,
    LITRYN_SYNTAX_LUA,
    LITRYN_SYNTAX_LUA_BODY,
    LITRYN_SYNTAX_LUA_PAYLOAD,
    LITRYN_SYNTAX_SPACE,
    LITRYN_SYNTAX_NEWLINE, /* Exact core command; invalid forms retain children/diagnostics. */
    /* Long-bracket literal group: opener TOKEN, optional opener line-ending
     * TRIVIA, optional payload, optional closing line-ending TRIVIA, closer
     * TOKEN or MISSING. A Content input of its owner, or a String value. */
    LITRYN_SYNTAX_LITERAL,
    LITRYN_SYNTAX_LITERAL_PAYLOAD,
    /* Inline maths \( ... \): opener TOKEN, optional MATH_PAYLOAD holding the exact
     * TeX notation, closer TOKEN or MISSING. Read in backslash pairs, so \\ never
     * closes it; braces nest inside it. */
    LITRYN_SYNTAX_MATH,
    LITRYN_SYNTAX_MATH_PAYLOAD,
    /* Prose ^{...} and _{...}: a fixed wrapper as STRONG is, its header TOKEN `^{` or `_{`,
     * its inline children, then its `}` TOKEN or MISSING. A ^ or _ not directly followed by
     * { is ordinary text, and a { after the closing } is ordinary prose grouping. */
    LITRYN_SYNTAX_SUPERSCRIPT,
    LITRYN_SYNTAX_SUBSCRIPT,
    /* A `|` directly in a \\row's body (LANGUAGE §8): one TOKEN ending a cell. Inside
     * \\cell{…}, nested braces or any other body a `|` is text; `\\|` writes one. */
    LITRYN_SYNTAX_CELL_SEPARATOR
} litryn_syntax_kind;

typedef enum litryn_syntax_expected
{
    LITRYN_SYNTAX_EXPECT_NOTHING = 0,
    LITRYN_SYNTAX_EXPECT_BYTE,
    LITRYN_SYNTAX_EXPECT_NAME,
    LITRYN_SYNTAX_EXPECT_VALUE,
    LITRYN_SYNTAX_EXPECT_CONTENT
} litryn_syntax_expected;

#define LITRYN_SYNTAX_FLAG_ERROR UINT32_C(1)
#define LITRYN_SYNTAX_FLAG_MISSING UINT32_C(2)

/* Copied inspection metadata, not the private node layout. Parent ranges may
 * overlap descendants. Only leaf slices own bytes. A missing node has zero
 * length/slices and an expected category (expected_byte for EXPECT_BYTE). */
typedef struct litryn_syntax_node_info
{
    litryn_syntax_kind kind;
    litryn_u32 flags;
    size_t start;
    size_t length;
    size_t child_count;
    size_t slice_count;
    litryn_syntax_expected expected;
    unsigned char expected_byte;
} litryn_syntax_node_info;

typedef struct litryn_syntax_slice
{
    size_t token_index;
    size_t start; /* Absolute source byte offset, contained in ledger token. */
    size_t length;
} litryn_syntax_slice;

/* Numeric codes identify syntax errors only; every current diagnostic is an
 * error. No per-diagnostic formatted allocation or semantic schema lookup. */
typedef enum litryn_syntax_diagnostic_code
{
    LITRYN_SYNTAX_DIAG_MISSING = 1,
    LITRYN_SYNTAX_DIAG_UNEXPECTED = 2,
    LITRYN_SYNTAX_DIAG_AGGREGATE = 3,
    LITRYN_SYNTAX_DIAG_STRING_ESCAPE = 4,
    LITRYN_SYNTAX_DIAG_STRING_BYTE = 5,
    LITRYN_SYNTAX_DIAG_NESTING = 9,
    LITRYN_SYNTAX_DIAG_PROSE_ESCAPE = 12,
    LITRYN_SYNTAX_DIAG_QUANTITY_OPERAND = 13,
    LITRYN_SYNTAX_DIAG_LUA_HEADER = 14,
    LITRYN_SYNTAX_DIAG_LUA_STRING = 15,
    LITRYN_SYNTAX_DIAG_CONTENT_COUNT = 16,
    LITRYN_SYNTAX_DIAG_UNTERMINATED_LITERAL = 17,
    LITRYN_SYNTAX_DIAG_UNTERMINATED_MATH = 18,
    LITRYN_SYNTAX_DIAG_SPACE_KIND = 19, /* \space(kind) names thin, hair, em, en or digit. */
    LITRYN_SYNTAX_DIAG_CONTENT_VALUE =
        21,                             /* `name: {…}`: an option value is never text in braces. */
    LITRYN_SYNTAX_DIAG_BARE_GROUP = 22, /* `a {b} c`: a `{` opening no body; `\{` writes one. */
    LITRYN_SYNTAX_DIAG_OPERATOR_SPACING =
        23, /* `1+2`, `a -b`: a binary `+` or `-` needs a space on each side (LANGUAGE §12). */
    LITRYN_SYNTAX_DIAG_COLOR_DIGITS = 24 /* `#0a0`: a colour has six hexadecimal digits. */
} litryn_syntax_diagnostic_code;

typedef struct litryn_syntax_diagnostic
{
    litryn_syntax_diagnostic_code code;
    size_t start;
    size_t length;
    size_t node;
} litryn_syntax_diagnostic;

/* Explicit allocator; context borrowed through destruction. Creates an unparsed
 * tree with revision/length/count zero and root NONE. Failure preserves output. */
litryn_result litryn_syntax_tree_create(litryn_allocator allocator, litryn_syntax_tree **out_tree);
void litryn_syntax_tree_destroy(litryn_syntax_tree *tree); /* NULL safe. */

/* Authored parsing: backslash commands, braced Content, colon values,
 * quantity arithmetic, opaque Lua, prose flow and explicit formatting.
 * Ordinary command suffix gaps admit soft newlines and structural comments,
 * stopping at blank physical lines. Empty
 * argument lists are optional on space/newline/blankline and valid on fixed
 * formatting; supplied nonempty options remain invalid for these built-ins.
 * Source remains authoritative. Parsing copies metadata, never source bytes.
 * The caller MUST supply tokens lexed from THIS source. Revision/length and
 * token coverage are checked, but equal owner-local revisions/lengths cannot
 * prove cross-object association. Source and stream must remain alive/unchanged
 * for the call; callbacks must not reenter or modify any of the three objects.
 *
 * Syntax errors succeed with diagnostics; allocation/overflow/invalid arguments
 * or revision mismatch preserve the entire previously published tree. A bounded
 * nesting fallback preserves the remaining bytes with an error, without crashing.
 * Successful replacement invalidates all prior parse-local indexes. No concurrency.
 * Allocator side effects (e.g. arena space) are not rolled back.
 *
 * Published metadata remains inspectable after source/stream destruction or
 * reuse. No source snapshot/pointers are retained. Reading bytes requires the
 * matching source revision; source changes make this CST stale. */
litryn_result litryn_syntax_tree_parse(litryn_syntax_tree *tree, const litryn_source *source,
                                       const litryn_token_stream *tokens,
                                       litryn_u64 expected_revision);

/* NULL yields zero (root yields NONE). A parsed empty source has one root. */
litryn_u64 litryn_syntax_tree_source_revision(const litryn_syntax_tree *tree);
size_t litryn_syntax_tree_source_length(const litryn_syntax_tree *tree);
/* Replace from one exact committed R -> R+1 transition. Source and tokens must
 * be associated and at new_revision; this tree must describe old_revision.
 * Transition storage is borrowed only for the call. Failure preserves the old
 * published tree, even when the source/tokens have advanced. Safe full fallback
 * is permitted. All node references must be reacquired after success. */
litryn_result litryn_syntax_tree_update(litryn_syntax_tree *tree, const litryn_source *source,
                                        const litryn_token_stream *tokens,
                                        const litryn_text_transition *transition);

size_t litryn_syntax_tree_node_count(const litryn_syntax_tree *tree);
size_t litryn_syntax_tree_root(const litryn_syntax_tree *tree);
size_t litryn_syntax_tree_ledger_count(const litryn_syntax_tree *tree);
size_t litryn_syntax_tree_diagnostic_count(const litryn_syntax_tree *tree);

/* All queries copy into caller storage outside tree allocations; no borrowed
 * pointers escape. Invalid object/index/output preserves output. Child/sibling
 * traversal is O(1) per step and returns NONE at the end, including for leaves. */
litryn_result litryn_syntax_tree_node(const litryn_syntax_tree *tree, size_t id,
                                      litryn_syntax_node_info *out_info);
litryn_result litryn_syntax_tree_first_child(const litryn_syntax_tree *tree, size_t id,
                                             size_t *out_child);
litryn_result litryn_syntax_tree_next_sibling(const litryn_syntax_tree *tree, size_t id,
                                              size_t *out_sibling);
litryn_result litryn_syntax_tree_slice(const litryn_syntax_tree *tree, size_t id, size_t index,
                                       litryn_syntax_slice *out_slice);
litryn_result litryn_syntax_tree_ledger_token(const litryn_syntax_tree *tree, size_t index,
                                              litryn_token *out_token);
litryn_result litryn_syntax_tree_diagnostic(const litryn_syntax_tree *tree, size_t index,
                                            litryn_syntax_diagnostic *out_diagnostic);
const char *litryn_syntax_kind_name(litryn_syntax_kind value);
const char *litryn_syntax_diagnostic_name(litryn_syntax_diagnostic_code value);

#endif
