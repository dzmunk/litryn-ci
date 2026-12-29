#ifndef LITRYN_AUTHORED_H
#define LITRYN_AUTHORED_H

#include <stdbool.h>

#include "litryn/source.h"
#include "litryn/source_id.h"
#include "litryn/types.h"

/* Prose, presentation, generic calls, values and opaque Lua.
 * Rebuild derived objects after changing the library; revision is not ABI identity. */
#define LITRYN_AUTHORED_CONTRACT_VERSION UINT32_C(26)
#define LITRYN_AUTHORED_INDEX_NONE UINT32_MAX

typedef struct litryn_authored_result litryn_authored_result;
typedef struct litryn_syntax_tree litryn_syntax_tree;

typedef struct litryn_authored_handle
{
    litryn_u32 index;
} litryn_authored_handle;

typedef struct litryn_authored_name
{
    litryn_u32 index;
} litryn_authored_name;

typedef enum litryn_authored_kind
{
    LITRYN_AUTHORED_DOCUMENT = 0,
    LITRYN_AUTHORED_CONTENT,
    LITRYN_AUTHORED_PARAGRAPH,
    /* A real paragraph separator within transparent source-owned flow. */
    LITRYN_AUTHORED_PARAGRAPH_SEPARATOR,

    LITRYN_AUTHORED_TEXT,
    LITRYN_AUTHORED_EMPHASIS,
    LITRYN_AUTHORED_STRONG,
    LITRYN_AUTHORED_STRIKE,
    LITRYN_AUTHORED_UNDERLINE,
    LITRYN_AUTHORED_SUPERSCRIPT, /* Prose ^{...} (LANGUAGE §12, "Scripts in prose"). */
    LITRYN_AUTHORED_SUBSCRIPT,   /* Prose _{...}. */
    /* Inline maths \( ... \) (LANGUAGE §12, "Maths"): a leaf whose PAYLOAD origin is the
     * exact notation, read by math_parse.c, never as text. */
    LITRYN_AUTHORED_MATH,

    LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
    LITRYN_AUTHORED_POSITIONAL_ARGUMENT,
    LITRYN_AUTHORED_BINDING,
    LITRYN_AUTHORED_STRING_LITERAL,
    LITRYN_AUTHORED_NUMBER_LITERAL,
    LITRYN_AUTHORED_BOOLEAN_LITERAL,
    LITRYN_AUTHORED_SENTINEL_LITERAL,
    LITRYN_AUTHORED_SYMBOL,
    LITRYN_AUTHORED_CONTENT_VALUE,
    LITRYN_AUTHORED_SEQUENCE,
    LITRYN_AUTHORED_RECORD,

    LITRYN_AUTHORED_UNARY,
    LITRYN_AUTHORED_BINARY,
    LITRYN_AUTHORED_MISSING,
    LITRYN_AUTHORED_INVALID_CONTENT,
    LITRYN_AUTHORED_INVALID_VALUE,
    LITRYN_AUTHORED_INVALID_EXPRESSION,
    LITRYN_AUTHORED_INVALID_ARGUMENT,
    LITRYN_AUTHORED_INVALID_FIELD,
    LITRYN_AUTHORED_LUA
} litryn_authored_kind;

typedef enum litryn_authored_core_form
{
    LITRYN_AUTHORED_CORE_NONE = 0,
    LITRYN_AUTHORED_CORE_DOCUMENT,
    LITRYN_AUTHORED_CORE_STYLE,
    /* Bodyless BlockFlow empty Paragraph marker; no fabricated Content/Text. */
    LITRYN_AUTHORED_CORE_BLANKLINE,
    /* Native semantic heading: a paragraph scope with level/label options. Its
     * appearance comes from the heading-N named style or native defaults. */
    LITRYN_AUTHORED_CORE_HEADING,
    /* Inline code: one literal-group input whose spaces/tabs display exactly.
     * Appearance comes from the declared `code` text style, if any. */
    LITRYN_AUTHORED_CORE_CODE,
    /* Block listing: one literal-group input whose spaces, tabs, line endings
     * and blank lines display exactly; never justified or hyphenated. */
    LITRYN_AUTHORED_CORE_LISTING,
    /* Inline link around ordinary formatted prose: url: String or to: label. */
    LITRYN_AUTHORED_CORE_LINK,
    /* Generated inline reference to a label; resolved before layout. */
    LITRYN_AUTHORED_CORE_REF,
    /* Generated current page number, admitted only in running furniture. */
    LITRYN_AUTHORED_CORE_PAGE_NUMBER,
    /* Block list holding only \\item children; markers are generated. */
    LITRYN_AUTHORED_CORE_LIST,
    /* One list item: block Content with a start indent and hanging marker. */
    LITRYN_AUTHORED_CORE_ITEM,
    /* Story-owned block figure that follows its place in the text. */
    LITRYN_AUTHORED_CORE_FIGURE,
    /* The caption paragraph of the enclosing figure. */
    LITRYN_AUTHORED_CORE_CAPTION,
    /* Explicit paragraph scope: \\style is only ever inline. */
    LITRYN_AUTHORED_CORE_BLOCK,
    /* Generated table of contents: read-only paragraphs from the semantic index. */
    LITRYN_AUTHORED_CORE_CONTENTS,
    /* Generated label of the last page, admitted where \\page-number is. */
    LITRYN_AUTHORED_CORE_PAGE_COUNT,
    /* The picture of the enclosing figure: an \\image, \\group or drawn shape written in its body.
     * Never a call and never a page-tree object; the figure reads its options. */
    LITRYN_AUTHORED_CORE_FIGURE_VISUAL,
    /* A table (LANGUAGE §8): a block whose code body holds \\row children and at most one
     * \\caption before or after them. */
    LITRYN_AUTHORED_CORE_TABLE,
    /* One table row: its cells, separated by `|` (each a paragraph separator), a cell being its
     * text or exactly one \\cell. */
    LITRYN_AUTHORED_CORE_ROW,
    /* A cell written with options: block Content. */
    LITRYN_AUTHORED_CORE_CELL,
    /* \\footnote or \\endnote: a generated reference mark where it is written; its block body is
     * set elsewhere (an endnote's where \\endnotes collects it). */
    LITRYN_AUTHORED_CORE_FOOTNOTE,
    LITRYN_AUTHORED_CORE_ENDNOTE,
    /* Where the endnotes written before it in its text are set, each after its number. */
    LITRYN_AUTHORED_CORE_ENDNOTES,
    /* An anchored object (LANGUAGE §5): an \image, \group or drawn shape (\rectangle,
     * \ellipse, \line, \path, \union, \intersect, \subtract) written in a story's text,
     * outside a figure. Never a call and never a page-tree object; it
     * stands where it is written, by its `anchor`: alone on its lines (`above`) or in its line. */
    LITRYN_AUTHORED_CORE_ANCHORED,
    /* Displayed maths (LANGUAGE §3, §12): `\\equation(id, style){…}`, a block whose one
     * literal body is its notation, set centred with its number, if numbered, at the right. */
    LITRYN_AUTHORED_CORE_EQUATION,
    /* `\\break(kind)` (LANGUAGE "\\break"): bodiless, between paragraphs; the next paragraph of
     * its text starts in the next column, frame, page, left or right page, whatever its style. */
    LITRYN_AUTHORED_CORE_BREAK,
    /* `\\today(format)` (LANGUAGE "\\today"): generated text, the document's `date:` or the
     * date given to the composition, in its text's language. */
    LITRYN_AUTHORED_CORE_TODAY
} litryn_authored_core_form;

#define LITRYN_AUTHORED_CORE_LAST LITRYN_AUTHORED_CORE_TODAY

/* Notes share the editing and nesting rules for a body set elsewhere. */
static inline bool litryn_authored_core_note(litryn_authored_core_form core)
{
    return core == LITRYN_AUTHORED_CORE_FOOTNOTE || core == LITRYN_AUTHORED_CORE_ENDNOTE;
}

/* Native scopes whose single Content body holds directly authored text. */
static inline bool litryn_authored_core_scope(litryn_authored_core_form core)
{
    return core == LITRYN_AUTHORED_CORE_STYLE || core == LITRYN_AUTHORED_CORE_BLOCK ||
           core == LITRYN_AUTHORED_CORE_HEADING || core == LITRYN_AUTHORED_CORE_LINK ||
           core == LITRYN_AUTHORED_CORE_LIST || core == LITRYN_AUTHORED_CORE_ITEM ||
           core == LITRYN_AUTHORED_CORE_FIGURE || core == LITRYN_AUTHORED_CORE_CAPTION ||
           core == LITRYN_AUTHORED_CORE_TABLE || core == LITRYN_AUTHORED_CORE_ROW ||
           core == LITRYN_AUTHORED_CORE_CELL;
}

/* Root declarations are ordered DOCUMENT_CONFIGURATION references. Structural
 * validity does not certify property support or apply document defaults. */
typedef struct litryn_authored_configuration_info
{
    size_t declaration_count;
    bool structurally_valid; /* Exactly one declaration, with no local issues. */
} litryn_authored_configuration_info;

typedef enum litryn_authored_origin_role
{
    LITRYN_AUTHORED_ORIGIN_WHOLE = 0,
    LITRYN_AUTHORED_ORIGIN_NAME,
    LITRYN_AUTHORED_ORIGIN_NAME_SEGMENT,
    LITRYN_AUTHORED_ORIGIN_OPERATOR,
    LITRYN_AUTHORED_ORIGIN_VALUE,
    LITRYN_AUTHORED_ORIGIN_ARGUMENT,
    LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST,
    LITRYN_AUTHORED_ORIGIN_BODY,
    LITRYN_AUTHORED_ORIGIN_CONTENT_ARGUMENT,
    LITRYN_AUTHORED_ORIGIN_LUA_BODY,
    LITRYN_AUTHORED_ORIGIN_PAYLOAD,
    LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER,
    LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER,
    LITRYN_AUTHORED_ORIGIN_SEPARATOR,
    LITRYN_AUTHORED_ORIGIN_GROUPING,
    LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT,
    LITRYN_AUTHORED_ORIGIN_ESCAPE_PAIR,
    LITRYN_AUTHORED_ORIGIN_ESCAPED_BYTE,
    LITRYN_AUTHORED_ORIGIN_PHYSICAL_NEWLINE,
    LITRYN_AUTHORED_ORIGIN_INVALID_BYTES,
    LITRYN_AUTHORED_ORIGIN_INSERTION_POINT
} litryn_authored_origin_role;

typedef enum litryn_authored_entry_kind
{
    LITRYN_AUTHORED_ENTRY_ARGUMENT = 0,
    LITRYN_AUTHORED_ENTRY_FIELD,
    LITRYN_AUTHORED_ENTRY_ELEMENT,
    LITRYN_AUTHORED_ENTRY_OPERAND,
    LITRYN_AUTHORED_ENTRY_VALUE,
    /* Ordered trailing Content, distinct from Content-valued options. */
    LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT,
    LITRYN_AUTHORED_ENTRY_RECOVERY
} litryn_authored_entry_kind;

typedef enum litryn_authored_reference_kind
{
    LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT = 0,
    LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION
} litryn_authored_reference_kind;

typedef enum litryn_authored_issue_domain
{
    LITRYN_AUTHORED_ISSUE_SYNTAX = 0,
    LITRYN_AUTHORED_ISSUE_LOWERING,
    LITRYN_AUTHORED_ISSUE_SEMANTIC_VALIDATION
} litryn_authored_issue_domain;

typedef enum litryn_authored_lowering_issue_code
{
    LITRYN_AUTHORED_LOWERING_DOCUMENT_WRONG_SITE = 1,
    LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT,
    LITRYN_AUTHORED_LOWERING_CONFIGURATION_ARGUMENT,
    LITRYN_AUTHORED_LOWERING_CONFIGURATION_DUPLICATE,
    LITRYN_AUTHORED_LOWERING_STYLE_ARGUMENT,
    LITRYN_AUTHORED_LOWERING_STYLE_DUPLICATE,
    LITRYN_AUTHORED_LOWERING_SHAPE,
    /* A heading outside a paragraph's text or block Content (inside a formatting command). */
    LITRYN_AUTHORED_LOWERING_HEADING_SITE,
    /* A listing outside a paragraph's text or block Content (inside a formatting command). */
    LITRYN_AUTHORED_LOWERING_LISTING_SITE,
    /* \\list, \\figure, \\table, \\block, \\contents or \\endnotes outside a paragraph's text
     * or block Content; an anchored block visual there but not alone on its lines. */
    LITRYN_AUTHORED_LOWERING_BLOCK_SITE,
    /* \\item outside \\list, \\caption outside \\figure or \\table, \\row outside \\table, or
     * \\cell outside \\row. */
    LITRYN_AUTHORED_LOWERING_CHILD_SITE,
    /* A blank line in a \\row's body: a cell of paragraphs is written as \\cell{…}. */
    LITRYN_AUTHORED_LOWERING_ROW_BLANK_LINE,
    /* A call's subject written a second time: by its name beside one written first without it,
     * or named twice (LANGUAGE §2). */
    LITRYN_AUTHORED_LOWERING_SUBJECT_TWICE,
    /* Maths that does not read (LANGUAGE §12 "Maths"), in a \\( … \\) or an \\equation, located
     * where its reading stops: a name maths has not, a form that does not match, & and \\\\
     * outside an equation's top level or a matrix, groups, scripts and arguments nested past the
     * bound, or bytes that are not text. */
    LITRYN_AUTHORED_LOWERING_MATH_NAME,
    LITRYN_AUTHORED_LOWERING_MATH_FORM,
    LITRYN_AUTHORED_LOWERING_MATH_ALIGN,
    LITRYN_AUTHORED_LOWERING_MATH_DEPTH,
    LITRYN_AUTHORED_LOWERING_MATH_BYTES,
    /* The text of a page option has no next column, frame or page for \\break. */
    LITRYN_AUTHORED_LOWERING_BREAK_IN_VALUE
} litryn_authored_lowering_issue_code;

typedef enum litryn_authored_missing_kind
{
    LITRYN_AUTHORED_MISSING_NAME = 0,
    LITRYN_AUTHORED_MISSING_VALUE,
    LITRYN_AUTHORED_MISSING_CONTENT,
} litryn_authored_missing_kind;

typedef enum litryn_authored_invalid_kind
{
    LITRYN_AUTHORED_INVALID_DOMAIN_CONTENT = 0,
    LITRYN_AUTHORED_INVALID_DOMAIN_VALUE,
    LITRYN_AUTHORED_INVALID_DOMAIN_EXPRESSION,
    LITRYN_AUTHORED_INVALID_DOMAIN_ARGUMENT,
    LITRYN_AUTHORED_INVALID_DOMAIN_FIELD,
} litryn_authored_invalid_kind;

typedef enum litryn_authored_text_fragment_kind
{
    LITRYN_AUTHORED_TEXT_LITERAL_BYTES = 0,
    LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION,
    LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE,
    LITRYN_AUTHORED_TEXT_INVALID,
    /* One U+0020; primary TEXT_FRAGMENT origin covers the complete command.
     * No secondary origin or interior visual boundaries. Never coalesced. */
    LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE,
    /* One ordinary U+0020 from an exact maximal ASCII space/tab source run.
     * Multi-byte runs and single tabs use this atom; a lone space stays literal. */
    LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE,
    /* One U+000A, exact complete bodyless newline command origin. */
    LITRYN_AUTHORED_TEXT_HARD_BREAK,
    /* The exact payload of one literal group: every byte, including spaces,
     * tabs and line endings, is data. No escapes, comments or commands. Its
     * whitespace display is chosen by the receiving context. */
    LITRYN_AUTHORED_TEXT_VERBATIM
} litryn_authored_text_fragment_kind;

typedef enum litryn_authored_string_fragment_kind
{
    LITRYN_AUTHORED_STRING_LITERAL_BYTES = 0,
    LITRYN_AUTHORED_STRING_KNOWN_ESCAPE,
    LITRYN_AUTHORED_STRING_UNICODE_ESCAPE,
    LITRYN_AUTHORED_STRING_INVALID
} litryn_authored_string_fragment_kind;

typedef enum litryn_authored_number_kind
{
    LITRYN_AUTHORED_NUMBER_INTEGER = 0,
    LITRYN_AUTHORED_NUMBER_DECIMAL,
    LITRYN_AUTHORED_NUMBER_QUANTITY,
    LITRYN_AUTHORED_NUMBER_PERCENTAGE
} litryn_authored_number_kind;

typedef enum litryn_authored_sentinel_kind
{
    LITRYN_AUTHORED_SENTINEL_NONE = 0
} litryn_authored_sentinel_kind;

typedef enum litryn_authored_operator
{
    LITRYN_AUTHORED_OPERATOR_NONE = 0,
    LITRYN_AUTHORED_OPERATOR_POSITIVE,
    LITRYN_AUTHORED_OPERATOR_NEGATIVE,
    LITRYN_AUTHORED_OPERATOR_ADD,
    LITRYN_AUTHORED_OPERATOR_SUBTRACT,
    LITRYN_AUTHORED_OPERATOR_MULTIPLY,
    LITRYN_AUTHORED_OPERATOR_DIVIDE,
} litryn_authored_operator;

/* What is wrong with a node. One INCOMPLETE is short of a part of its own, or of an argument or a
 * body it is written with that is; what stands in a body is whole or not for itself. */
#define LITRYN_AUTHORED_NODE_ERROR UINT32_C(1)
#define LITRYN_AUTHORED_NODE_INCOMPLETE UINT32_C(2)
#define LITRYN_AUTHORED_NODE_HAS_ISSUES UINT32_C(4)
#define LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES UINT32_C(8)

typedef struct litryn_authored_source_entry
{
    litryn_source_id id;
    litryn_u64 revision;
    size_t length;
} litryn_authored_source_entry;

typedef struct litryn_authored_origin
{
    litryn_u32 source_entry;
    size_t start;
    size_t length;
    litryn_authored_origin_role role;
    litryn_u32 occurrence;
} litryn_authored_origin;

typedef struct litryn_authored_node_info
{
    litryn_authored_kind kind;
    litryn_u32 flags;
    size_t child_count;
    size_t entry_count;
    size_t reference_count;
    size_t origin_count;
    size_t issue_count;
} litryn_authored_node_info;

typedef struct litryn_authored_entry
{
    /* Labeled ownership edge; target has exactly one ownership parent. */
    litryn_authored_entry_kind kind;
    litryn_authored_handle target;
} litryn_authored_entry;

typedef struct litryn_authored_reference
{
    /* Non-owning result-local view/graph edge. */
    litryn_authored_reference_kind kind;
    litryn_authored_handle target;
} litryn_authored_reference;

typedef struct litryn_authored_issue
{
    litryn_authored_issue_domain domain;
    litryn_u32 code;
    bool has_origin;
    litryn_authored_origin origin;
} litryn_authored_issue;

typedef struct litryn_authored_text_fragment
{
    litryn_authored_text_fragment_kind kind;
    litryn_u32 value;
    litryn_authored_origin origin;
    bool has_secondary_origin;
    litryn_authored_origin secondary_origin;
} litryn_authored_text_fragment;

typedef struct litryn_authored_string_fragment
{
    litryn_authored_string_fragment_kind kind;
    litryn_u32 value;
    litryn_authored_origin origin;
    bool has_secondary_origin;
    litryn_authored_origin secondary_origin;
} litryn_authored_string_fragment;

typedef struct litryn_authored_lua_info
{
    bool complete;
} litryn_authored_lua_info;

typedef struct litryn_authored_construct_info
{
    bool has_name;
    litryn_authored_name name;
    litryn_authored_core_form core_form;
    bool complete; /* Not INCOMPLETE. */
    /* Complete, or short of no more than the closer of a body of blocks, which closes where it
     * recovers (LANGUAGE "Problems and their stand-ins"). */
    bool closes;
} litryn_authored_construct_info;

typedef struct litryn_authored_number_info
{
    litryn_authored_number_kind category;
    bool has_sign;
    bool has_fraction;
    bool has_unit;
    bool has_percentage;
} litryn_authored_number_info;

litryn_authored_handle litryn_authored_handle_null(void);
bool litryn_authored_handle_is_valid(litryn_authored_handle handle);
bool litryn_authored_handle_equal(litryn_authored_handle left, litryn_authored_handle right);

/* Results are immutable and allocator-owned. NULL destruction is safe. */
void litryn_authored_result_destroy(litryn_authored_result *result);
litryn_u32 litryn_authored_result_contract_version(const litryn_authored_result *result);
size_t litryn_authored_result_source_count(const litryn_authored_result *result);
/* Every node handle is below the node count, but a result made by an edit may hold handles below
 * it that name no node: an edit never gives a live node another handle, so a removed node's handle
 * is left a hole (PUBLISHING "The paragraph-local edit"). Walk the nodes with next_node: from a
 * null handle, each call sets *handle to the next handle naming a node, false after the last. */
size_t litryn_authored_result_node_count(const litryn_authored_result *result);
bool litryn_authored_result_next_node(const litryn_authored_result *result,
                                      litryn_authored_handle *handle);
litryn_authored_handle litryn_authored_result_root(const litryn_authored_result *result);

litryn_result litryn_authored_result_source(const litryn_authored_result *result, size_t index,
                                            litryn_authored_source_entry *out_entry);
litryn_result litryn_authored_result_node(const litryn_authored_result *result,
                                          litryn_authored_handle handle,
                                          litryn_authored_node_info *out_info);
litryn_result litryn_authored_result_child(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t index,
                                           litryn_authored_handle *out_child);
litryn_result litryn_authored_result_entry(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t index,
                                           litryn_authored_entry *out_entry);
litryn_result litryn_authored_result_reference(const litryn_authored_result *result,
                                               litryn_authored_handle owner, size_t index,
                                               litryn_authored_reference *out_reference);
litryn_result litryn_authored_result_origin(const litryn_authored_result *result,
                                            litryn_authored_handle owner, size_t index,
                                            litryn_authored_origin *out_origin);
/* Where a node is written, whole: a construct's call without the indentation before it and the line
 * end it takes in where it stands on lines of its own; for one that syntax found missing, the place
 * it is missing from. */
litryn_result litryn_authored_result_whole(const litryn_authored_result *result,
                                           litryn_authored_handle owner,
                                           litryn_authored_origin *out_origin);
/* The same with what litryn_authored_result_whole leaves out of a construct on lines of its own:
 * those lines, whole. */
litryn_result litryn_authored_result_lines(const litryn_authored_result *result,
                                           litryn_authored_handle owner,
                                           litryn_authored_origin *out_origin);
litryn_result litryn_authored_result_issue(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t index,
                                           litryn_authored_issue *out_issue);

litryn_result litryn_authored_result_text_fragment_count(const litryn_authored_result *result,
                                                         litryn_authored_handle text,
                                                         size_t *out_count);
litryn_result litryn_authored_result_text_fragment(const litryn_authored_result *result,
                                                   litryn_authored_handle text, size_t index,
                                                   litryn_authored_text_fragment *out_fragment);
litryn_result litryn_authored_result_string_fragment_count(const litryn_authored_result *result,
                                                           litryn_authored_handle string,
                                                           size_t *out_count);
litryn_result litryn_authored_result_string_fragment(const litryn_authored_result *result,
                                                     litryn_authored_handle string, size_t index,
                                                     litryn_authored_string_fragment *out_fragment);
litryn_result litryn_authored_result_root_content(const litryn_authored_result *result,
                                                  litryn_authored_handle *out_content);
litryn_result litryn_authored_result_configuration(const litryn_authored_result *result,
                                                   litryn_authored_handle document,
                                                   litryn_authored_configuration_info *out_info);

litryn_result litryn_authored_result_name(const litryn_authored_result *result,
                                          litryn_authored_handle handle,
                                          litryn_authored_name *out_name);
litryn_result litryn_authored_result_name_segment_count(const litryn_authored_result *result,
                                                        litryn_authored_name name,
                                                        size_t *out_count);
litryn_result litryn_authored_result_name_segment(const litryn_authored_result *result,
                                                  litryn_authored_name name, size_t index,
                                                  litryn_authored_origin *out_origin);
litryn_result litryn_authored_result_lua(const litryn_authored_result *result,
                                         litryn_authored_handle lua,
                                         litryn_authored_lua_info *out_info);
litryn_result litryn_authored_result_construct(const litryn_authored_result *result,
                                               litryn_authored_handle construct,
                                               litryn_authored_construct_info *out_info);
litryn_result litryn_authored_result_number(const litryn_authored_result *result,
                                            litryn_authored_handle number,
                                            litryn_authored_number_info *out_info);
litryn_result litryn_authored_result_scalar(const litryn_authored_result *result,
                                            litryn_authored_handle scalar, litryn_u32 *out_value);
litryn_result litryn_authored_result_operator(const litryn_authored_result *result,
                                              litryn_authored_handle expression,
                                              litryn_authored_operator *out_operator);
litryn_result litryn_authored_result_missing(const litryn_authored_result *result,
                                             litryn_authored_handle missing,
                                             litryn_authored_missing_kind *out_kind,
                                             bool *out_has_expected_byte,
                                             unsigned char *out_expected_byte);
litryn_result litryn_authored_result_invalid(const litryn_authored_result *result,
                                             litryn_authored_handle invalid,
                                             litryn_authored_invalid_kind *out_kind);

/* Validates caller-supplied source identity, revision, and length. Compaction at
 * the same revision remains compatible. No source pointer is retained. */
litryn_result litryn_authored_result_validate_source(const litryn_authored_result *result,
                                                     size_t source_entry,
                                                     litryn_source_id source_id,
                                                     const litryn_source *source);
/* The Source holding an origin's bytes: `source` when the origin's entry is the one `source_id`
 * names, else the Source a composed result (a document with \\include) binds to that entry; NULL
 * when neither, or when that Source's revision or length differs from the entry's. */
const litryn_source *litryn_authored_result_origin_source(const litryn_authored_result *result,
                                                          const litryn_authored_origin *origin,
                                                          litryn_source_id source_id,
                                                          const litryn_source *source);
/* The entry of a composed result's main file (the one holding \\document): 0 unless entry 0, the
 * caller's own Source, is an included file opened within its book; 0 for any other result. */
size_t litryn_authored_result_main_entry(const litryn_authored_result *result);
/* The files a result is made of: its sources, but for entry 0 where that is a library in its own
 * session, which stands beside the book it is used in and of which nothing is lowered. */
size_t litryn_authored_result_file_count(const litryn_authored_result *result);
/* True when an origin's bytes lie within its own entry's length; in a composed result any entry,
 * each file's offsets its own. */
bool litryn_authored_result_origin_fits(const litryn_authored_result *result,
                                        const litryn_authored_origin *origin);
/* Copies an origin's bytes from its own file's Source (see origin_source). */
litryn_result litryn_authored_result_copy_origin(const litryn_authored_result *result,
                                                 const litryn_authored_origin *origin,
                                                 litryn_source_id source_id,
                                                 const litryn_source *source, void *destination);

/* Fully lowers one canonical CST/source revision into a new immutable authored
 * result. Syntax errors are represented in the result. Invalid association,
 * allocation, overflow, corrupt syntax, or resource limits leave *out_result
 * unchanged. No source, token-stream, or syntax-tree pointer is retained. */
litryn_result litryn_authored_lower_full(litryn_allocator allocator, const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         litryn_source_id source_id,
                                         litryn_authored_result **out_result);

const char *litryn_authored_kind_name(litryn_authored_kind kind);

#endif
