#include "command_names.h"
#include "hexadecimal.h"
#include "parser_cursor.h"
#include "parser_restart.h"
#include "syntax_internal.h"
#include "syntax_surroundings.h"

#include "space_kind.h"
#include <assert.h>
#include <string.h>

/* Implementation safety bound, not a language limit. Includes expression,
 * structural and Content recursion. No unbounded native-stack recursion. Its deepest admitted
 * nesting, 61 inline commands in a paginate's paragraph, compiles whole in under 300 KiB of stack
 * and is edited in a live session in under 512 KiB (tests litryn.stack_inline-61 and
 * litryn.native_deep_edit; docs/VALIDATION.md "Stack"). */
#define PARSER_DEPTH_LIMIT 64u

typedef struct binding_context
{
    bool active;
    size_t line;
    size_t indentation;
} binding_context;

typedef enum content_flow
{
    CONTENT_FLOW_CONTEXTUAL = 0,
    CONTENT_FLOW_BLOCK,
    CONTENT_FLOW_PRESENTATION,
    /* No body's: a paragraph goes on at a command, maths or a script, in a node of its own, or in a
     * body with flow CONTENT_FLOW_PRESENTATION, which holds what paragraphs do. */
    CONTENT_FLOW_INLINE,
    CONTENT_FLOW_GOES_ON,
    /* A line of a literal's body, with what it is read by added (literal_body): the last. */
    CONTENT_FLOW_LITERAL
} content_flow;

typedef enum command_flow
{
    COMMAND_FLOW_CONTEXTUAL = 0,
    COMMAND_FLOW_BLOCK,
    COMMAND_FLOW_INLINE,
    COMMAND_FLOW_PRESENTATION
} command_flow;

/* Where a `{` opens text as a value: in `header:` and `footer:` of a page's owner (LANGUAGE
 * "Headers and footers"), written there or at a key of their record. */
typedef enum text_value
{
    TEXT_VALUE_NONE,
    TEXT_VALUE_OPTIONS, /* The next arguments are such an owner's. */
    TEXT_VALUE_OPTION,  /* The next value is the option's: text, or a record of it by key. */
    TEXT_VALUE_KEY      /* The next value is that record's key's. */
} text_value;

/* What an edit is read again from (update_locally). */
typedef struct island_reader island_reader;

/* Recursive activations retain owning node/open offset and Content boundary;
 * this bounded delimiter stack identifies ancestor closers. Binding context is
 * restored on return, so sibling recovery never searches previous nodes. */
typedef struct parser
{
    litryn_syntax_builder *tree;
    litryn_parser_cursor cursor;
    litryn_result result;
    size_t depth;
    unsigned char closers[PARSER_DEPTH_LIMIT];
    size_t frame_count;
    size_t construct_indent;
    size_t checkpoint_start, lookahead_start, lookahead_end;
    size_t child_start; /* Of the body's child being read (content_child). */
    binding_context binding;
    bool panic;
    bool body_code;   /* The next Content body belongs to a code-body owner. */
    bool body_row;    /* The next Content body is a \\row's: a `|` there ends a cell. */
    bool body_inline; /* The next Content body is inline text: it ends at a blank line. */
    bool inline_text; /* The innermost open body is inline text. */
    bool goes_on;     /* Its paragraph, with no node of its own, does: CONTENT_FLOW_GOES_ON. */
    bool value_call;  /* The next construct is a call written as an option value. */
    text_value text;
    bool unremembered; /* Private comparison control: look ahead without the memo. */
    /* The edit whose last tree gives the children of a body that stand as they stood
     * (keep_children), and the bytes those had; NULL for a source read whole. */
    const island_reader *edit;
    size_t kept_bytes;
} parser;

/* Whether `\\space`'s argument at [start, start + length) names a kind, around trivia. */
static bool space_kind(litryn_parser_cursor cursor, size_t start, size_t length)
{
    unsigned char name[8];
    size_t used = 0;
    bool ended = false;
    if (litryn_parser_cursor_seek(&cursor, start) != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < length; ++i)
    {
        const int byte = litryn_parser_peek(&cursor, i);
        if (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r')
        {
            ended = used != 0;
            continue;
        }
        if (byte < 0 || ended || used == sizeof(name))
        {
            return false; /* One name. */
        }
        name[used++] = (unsigned char)byte;
    }
    return litryn_space_kind_scalar(name, used) != 0;
}

/* The node holding `\\space`'s kind: its first argument when that is written without a name, or
 * a first `kind:` binding's value (LANGUAGE §2); LITRYN_SYNTAX_NONE for any other argument. */
static size_t space_kind_node(parser *p, size_t argument);

static size_t parse_content(parser *p, bool root);
static size_t parse_content_flow(parser *p, bool root, content_flow flow);
static size_t parse_construct(parser *p);
static size_t parse_value(parser *p);
static size_t parse_quantity(parser *p, unsigned int minimum);
static bool numeric_node(parser *p, size_t id);
static size_t parse_lua_body(parser *p);
static bool literal_ahead(parser *p, litryn_parser_cursor cursor);
static size_t parse_literal(parser *p, bool brackets, bool listing);
static size_t parse_arguments(parser *p);
static size_t parse_inline_math(parser *p);
static bool standalone_ahead(parser *p);
static size_t parse_formatting(parser *p, litryn_syntax_kind kind, litryn_parser_cursor name_end,
                               content_flow flow);
static void content_child(parser *p, size_t parent, bool root, size_t start, content_flow flow,
                          bool pointed);
static size_t restart_point(parser *p, bool root, size_t content_start, content_flow flow);
static bool keep_children(parser *p, size_t parent, bool root, size_t start, content_flow flow);
static size_t take_children(parser *p, size_t parent, litryn_syntax_checkpoint now,
                            litryn_syntax_checkpoint *past);
static litryn_syntax_checkpoint checkpoint(const parser *p, bool root, size_t content_start,
                                           content_flow flow);
static size_t add_restart_point(parser *p, litryn_syntax_checkpoint c);
static void closes_here(parser *p, size_t body);
static void restore_cursor(parser *p, size_t position, litryn_syntax_checkpoint c);

static bool digit(int c)
{
    return c >= '0' && c <= '9';
}

static bool letter(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool name_start(int c)
{
    return litryn_name_start(c, false);
}

static bool horizontal(int c)
{
    return c == ' ' || c == '\t';
}

static bool closer(int c)
{
    return c == ')' || c == '}';
}

static bool punctuation(int c)
{
    return (c >= 0x21 && c <= 0x2f) || (c >= 0x3a && c <= 0x40) || (c >= 0x5b && c <= 0x60) ||
           (c >= 0x7b && c <= 0x7e);
}

static int peek(const parser *p)
{
    return p->result == LITRYN_OK ? litryn_parser_peek(&p->cursor, 0) : -1;
}

static litryn_syntax_node_record *node(parser *p, size_t id)
{
    return litryn_syntax_table_at(&p->tree->nodes, id);
}

static void append(parser *p, litryn_syntax_table *table, const void *item)
{
    if (p->result == LITRYN_OK)
    {
        p->result = litryn_syntax_table_append(table, item);
    }
}

static size_t begin(parser *p, litryn_syntax_kind kind, size_t start)
{
    litryn_syntax_node_record item = {0};
    const size_t id = p->tree->nodes.length;
    if (p->result != LITRYN_OK)
    {
        return LITRYN_SYNTAX_NONE;
    }
    item.info.kind = kind;
    item.info.start = start;
    item.parent = item.first_child = item.last_child = item.next_sibling = LITRYN_SYNTAX_NONE;
    item.checkpoint = LITRYN_SYNTAX_NONE;
    append(p, &p->tree->nodes, &item);
    return p->result == LITRYN_OK ? id : LITRYN_SYNTAX_NONE;
}

static void attach(parser *p, size_t parent, size_t child)
{
    litryn_syntax_node_record *owner;
    if (p->result != LITRYN_OK || child == LITRYN_SYNTAX_NONE)
    {
        return;
    }
    owner = node(p, parent);
    assert(node(p, child)->parent == LITRYN_SYNTAX_NONE);
    node(p, child)->parent = parent;
    if (owner->last_child == LITRYN_SYNTAX_NONE)
    {
        owner->first_child = child;
    }
    else
    {
        node(p, owner->last_child)->next_sibling = child;
    }
    owner->last_child = child;
    ++owner->info.child_count; /* Bounded by the allocated node count. */
}

static size_t finish(parser *p, size_t id)
{
    if (p->result == LITRYN_OK && id != LITRYN_SYNTAX_NONE)
    {
        node(p, id)->info.length = p->cursor.position - node(p, id)->info.start;
    }
    return id;
}

static void diagnose(parser *p, size_t id, litryn_syntax_diagnostic_code code, size_t start,
                     size_t length)
{
    const litryn_syntax_diagnostic diagnostic = {
        .code = code,
        .start = start,
        .length = length,
        .node = id,
    };
    if (p->result != LITRYN_OK)
    {
        return;
    }
    node(p, id)->info.flags |= LITRYN_SYNTAX_FLAG_ERROR;
    p->panic = true;
    append(p, &p->tree->diagnostics, &diagnostic);
}

static size_t leaf(parser *p, size_t parent, litryn_syntax_kind kind, size_t length)
{
    const size_t start = p->cursor.position;
    const size_t id = begin(p, kind, start);
    assert(length <= p->cursor.length - start);
    if (p->result == LITRYN_OK)
    {
        litryn_parser_advance(&p->cursor, length);
        finish(p, id);
        if (parent != LITRYN_SYNTAX_NONE)
        {
            attach(p, parent, id);
        }
    }
    return id;
}

static size_t missing(parser *p, size_t parent, litryn_syntax_expected expected, int byte)
{
    const size_t id = begin(p, LITRYN_SYNTAX_MISSING, p->cursor.position);
    if (p->result == LITRYN_OK)
    {
        node(p, id)->info.flags = LITRYN_SYNTAX_FLAG_MISSING;
        node(p, id)->info.expected = expected;
        node(p, id)->info.expected_byte = (unsigned char)byte;
        if (parent != LITRYN_SYNTAX_NONE)
        {
            attach(p, parent, id);
        }
        diagnose(p, id, LITRYN_SYNTAX_DIAG_MISSING, p->cursor.position, 0);
    }
    return id;
}

static void unexpected(parser *p, size_t parent, size_t length)
{
    const size_t start = p->cursor.position;
    const size_t id = leaf(p, parent, LITRYN_SYNTAX_ERROR, length);
    diagnose(p, id, LITRYN_SYNTAX_DIAG_UNEXPECTED, start, length);
}

static bool enter(parser *p, size_t *fallback)
{
    if (p->result != LITRYN_OK)
    {
        *fallback = LITRYN_SYNTAX_NONE;
        return false;
    }
    if (p->depth == PARSER_DEPTH_LIMIT)
    {
        const size_t start = p->cursor.position;
        *fallback = leaf(p, LITRYN_SYNTAX_NONE, LITRYN_SYNTAX_ERROR, p->cursor.length - start);
        diagnose(p, *fallback, LITRYN_SYNTAX_DIAG_NESTING, start, p->cursor.position - start);
        return false;
    }
    ++p->depth;
    return true;
}

static void open_frame(parser *p, int close)
{
    assert(p->frame_count < PARSER_DEPTH_LIMIT);
    p->closers[p->frame_count++] = (unsigned char)close;
}

static bool ancestor_closer(const parser *p, int c)
{
    for (size_t i = 0; i < p->frame_count; ++i)
    {
        if (p->closers[i] == c)
        {
            return true;
        }
    }
    return false;
}

static void expect_byte(parser *p, size_t parent, int byte)
{
    if (peek(p) == byte)
    {
        leaf(p, parent, LITRYN_SYNTAX_TOKEN, 1);
    }
    else
    {
        missing(p, parent, LITRYN_SYNTAX_EXPECT_BYTE, byte);
    }
}

static void close_frame(parser *p, size_t parent)
{
    const int byte = p->closers[p->frame_count - 1];
    expect_byte(p, parent, byte);
    --p->frame_count;
}

static bool name_continues(const litryn_parser_cursor *cursor)
{
    const int byte = litryn_parser_peek(cursor, 0);
    return litryn_parser_name_continues(byte, byte == '-' ? litryn_parser_peek(cursor, 1) : -1);
}

/* Whether a dot at the cursor qualifies the name before it: one a letter follows (`\\house.note`);
 * any other dot, a sentence's included, ends the name (`\\tab.`). */
static bool qualifies(const litryn_parser_cursor *cursor)
{
    return litryn_parser_peek(cursor, 0) == '.' && name_start(litryn_parser_peek(cursor, 1));
}

static bool keyword(litryn_parser_cursor cursor, const char *word)
{
    if (!litryn_parser_matches(cursor, word))
    {
        return false;
    }
    litryn_parser_advance(&cursor, strlen(word)); /* Internal ASCII grammar constant. */
    return !name_continues(&cursor);
}

static void scan_name(litryn_parser_cursor *cursor)
{
    if (!name_start(litryn_parser_peek(cursor, 0)))
    {
        return;
    }
    do
    {
        litryn_parser_advance(cursor, 1);
    } while (name_continues(cursor));
}

static void scan_horizontal(litryn_parser_cursor *cursor)
{
    while (horizontal(litryn_parser_peek(cursor, 0)))
    {
        litryn_parser_advance(cursor, 1);
    }
}

static bool exact_unqualified_command(litryn_parser_cursor cursor, const char *name,
                                      litryn_parser_cursor *out_end)
{
    const size_t length = strlen(name);
    if (litryn_parser_peek(&cursor, 0) != '\\')
    {
        return false;
    }
    litryn_parser_advance(&cursor, 1);
    if (!litryn_parser_matches(cursor, name))
    {
        return false;
    }
    litryn_parser_advance(&cursor, length);
    if (name_continues(&cursor) || qualifies(&cursor))
    {
        return false;
    }
    if (out_end != NULL)
    {
        *out_end = cursor;
    }
    return true;
}

/* The unqualified name of the command at the cursor, read once (the longest run of name bytes
 * after the backslash, as exact_unqualified_command ends a name, not before a dot a letter
 * follows), to be compared with each name of a list rather than the cursor matched name by name.
 * Its length, 0 where there is none or it is longer than any of them. */
static size_t command_name_at(litryn_parser_cursor cursor,
                              unsigned char name[LITRYN_COMMAND_NAME_BYTES])
{
    size_t length = 0;
    if (litryn_parser_peek(&cursor, 0) != '\\')
    {
        return 0;
    }
    litryn_parser_advance(&cursor, 1);
    while (name_continues(&cursor))
    {
        if (length == LITRYN_COMMAND_NAME_BYTES)
        {
            return 0;
        }
        name[length++] = (unsigned char)litryn_parser_peek(&cursor, 0);
        litryn_parser_advance(&cursor, 1);
    }
    return qualifies(&cursor) ? 0 : length;
}

/* The built-in command's flow at the cursor, or contextual. */
static command_flow command_flow_at(litryn_parser_cursor cursor)
{
    unsigned char name[LITRYN_COMMAND_NAME_BYTES];
    const size_t length = command_name_at(cursor, name);
#define FLOW(text, flow, syntax, core) \
    if (length == sizeof(text) - 1 && !memcmp(name, text, length)) \
    { \
        return COMMAND_FLOW_##flow; \
    }
    LITRYN_COMMAND_CATALOG(FLOW)
#undef FLOW
    return COMMAND_FLOW_CONTEXTUAL;
}

/* Whether the command at the cursor has a body of parts, which is code: a comment may follow a
 * part on its line. Decided by built-in names only. */
static bool parts_body_at(litryn_parser_cursor cursor)
{
    unsigned char name[LITRYN_COMMAND_NAME_BYTES];
    const size_t length = command_name_at(cursor, name);
    return litryn_command_holds_parts(name, length);
}

/* Whether a declaration begins at the cursor at the file's root, where each is a statement of its
 * own, wherever it stands on its line (FRONTEND "The root"). Decided by built-in names only. */
static bool declares_at(const parser *p)
{
    unsigned char name[LITRYN_COMMAND_NAME_BYTES];
    const size_t length = p->frame_count == 0 ? command_name_at(p->cursor, name) : 0;
    const litryn_built_in_command *command = length ? litryn_command_find(name, length) : NULL;
    return command && ((unsigned)command->stands & litryn_command_root().stands) != 0;
}

/* Built-in commands whose body is inline text, one paragraph (LANGUAGE §12 "Bodies"): unclosed,
 * it ends before a blank line, so it never takes the paragraphs after it (LANGUAGE "Problems and
 * their stand-ins"). Decided by built-in names only. */
static bool inline_body_at(litryn_parser_cursor cursor)
{
    static const char *const names[] = {"color", "format", "nobreak", "heading", "link", "caption"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
    {
        if (exact_unqualified_command(cursor, names[i], NULL))
        {
            return true;
        }
    }
    return false;
}

/* Built-in text commands that take no body (LANGUAGE §12 "Bodies"): a group after one, `{}`
 * included, is a diagnosed body it does not take. Their names are reserved, so no declaration can
 * give one a body. Page-tree calls and declarations, whose names a declaration may reuse, judge a
 * body where they are read (`fields`). */
static bool bodiless_at(litryn_parser_cursor cursor)
{
    static const char *const names[] = {"space", "tab",      "newline",     "blankline",
                                        "break", "document", "page-number", "page-count",
                                        "ref",   "contents", "endnotes",    "today"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
    {
        if (exact_unqualified_command(cursor, names[i], NULL))
        {
            return true;
        }
    }
    return false;
}

/* Built-in text commands that take one body (LANGUAGE §12 "Bodies"): one written without it is
 * incomplete, its opening brace missing, and stands in as its bytes. Decided by built-in names
 * only; the compact ones (`\\strong`) say so where they are read. */
static bool bodied_at(litryn_parser_cursor cursor)
{
    static const char *const names[] = {
        "format",  "color", "nobreak", "block",    "align",    "quote",  "title", "author",
        "heading", "link",  "verb",    "verbatim", "equation", "list",   "item",  "figure",
        "table",   "row",   "cell",    "caption",  "footnote", "endnote"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
    {
        if (exact_unqualified_command(cursor, names[i], NULL))
        {
            return true;
        }
    }
    return false;
}

static content_flow command_body_flow(litryn_parser_cursor cursor)
{
    /* A note's mark stands in its paragraph, but its body holds paragraphs of its own, as an
     * item's does (LANGUAGE §12). */
    if (exact_unqualified_command(cursor, "footnote", NULL) ||
        exact_unqualified_command(cursor, "endnote", NULL))
    {
        return CONTENT_FLOW_CONTEXTUAL;
    }
    if (command_flow_at(cursor) == COMMAND_FLOW_PRESENTATION)
    {
        return CONTENT_FLOW_PRESENTATION;
    }
    if (command_flow_at(cursor) == COMMAND_FLOW_BLOCK)
    {
        return CONTENT_FLOW_BLOCK;
    }
    return CONTENT_FLOW_CONTEXTUAL;
}

static litryn_syntax_kind explicit_core_kind_at(litryn_parser_cursor cursor,
                                                litryn_parser_cursor *out_name_end)
{
#define COMPACT(name, flow, syntax, core) \
    if (LITRYN_SYNTAX_##syntax != LITRYN_SYNTAX_SOURCE && \
        exact_unqualified_command(cursor, name, out_name_end)) \
        return LITRYN_SYNTAX_##syntax;
    LITRYN_COMMAND_CATALOG(COMPACT)
#undef COMPACT
    return LITRYN_SYNTAX_SOURCE;
}

/* Trivia lookahead copies only cursor state. It never allocates, publishes nodes,
 * or discards comments. Actual consumption below creates source-owning leaves. */
static size_t trivia_part(litryn_parser_cursor *cursor, bool stop_newline, bool panic,
                          bool *comment)
{
    const size_t start = cursor->position;
    int c = litryn_parser_peek(cursor, 0);
    *comment = false;
    if (horizontal(c))
    {
        scan_horizontal(cursor);
    }
    else if (litryn_parser_newline(cursor) != 0)
    {
        if (stop_newline || (panic && cursor->line_prefix))
        {
            return 0;
        }
        litryn_parser_advance(cursor, litryn_parser_newline(cursor));
    }
    else if (litryn_parser_comment_opens(*cursor))
    {
        *comment = true;
        litryn_parser_comment(cursor);
    }
    return cursor->position - start;
}

static litryn_parser_cursor after_trivia(const parser *p, bool stop_newline)
{
    litryn_parser_cursor cursor = p->cursor;
    bool comment;
    while (trivia_part(&cursor, stop_newline, p->panic, &comment) != 0)
    {
    }
    return cursor;
}

static void trivia(parser *p, size_t parent, bool stop_newline)
{
    while (p->result == LITRYN_OK)
    {
        litryn_parser_cursor end = p->cursor;
        bool comment;
        const size_t length = trivia_part(&end, stop_newline, p->panic, &comment);
        if (length == 0)
        {
            break;
        }
        p->cursor.length = end.length;
        leaf(p, parent, comment ? LITRYN_SYNTAX_COMMENT : LITRYN_SYNTAX_TRIVIA, length);
    }
}

static void lookahead_dependency(parser *p, size_t end)
{
    if (end >= p->lookahead_end)
    {
        p->lookahead_start = p->checkpoint_start;
        p->lookahead_end = end;
    }
}

static bool named_ahead(litryn_parser_cursor cursor)
{
    bool comment;
    if (!name_start(litryn_parser_peek(&cursor, 0)))
    {
        return false;
    }
    scan_name(&cursor);
    while (trivia_part(&cursor, false, false, &comment) != 0)
    {
    }
    return litryn_parser_peek(&cursor, 0) == ':';
}

static bool sibling(const parser *p, litryn_parser_cursor cursor)
{
    return p->binding.active && cursor.line_start > p->binding.line && cursor.line_prefix &&
           cursor.indentation <= p->binding.indentation && named_ahead(cursor);
}

/* Reserved value entry, independent of indentation and unknown command names. */
static bool lua_value_ahead(litryn_parser_cursor cursor)
{
    return exact_unqualified_command(cursor, "lua", NULL);
}

static bool restart(const parser *p, const litryn_parser_cursor *cursor)
{
    return (litryn_parser_peek(cursor, 0) == '\\' && letter(litryn_parser_peek(cursor, 1)) &&
            cursor->line_prefix && cursor->indentation <= p->construct_indent) ||
           (p->panic && cursor->line_prefix && litryn_parser_newline(cursor) != 0);
}

static bool value_boundary(const parser *p, const litryn_parser_cursor *cursor)
{
    const int c = litryn_parser_peek(cursor, 0);
    return c < 0 || c == ',' || closer(c) || restart(p, cursor) || sibling(p, *cursor);
}

static size_t qualified_name(parser *p)
{
    const size_t id = begin(p, LITRYN_SYNTAX_QUALIFIED_NAME, p->cursor.position);
    if (!name_start(peek(p)))
    {
        missing(p, id, LITRYN_SYNTAX_EXPECT_NAME, 0);
    }
    else
    {
        for (;;)
        {
            litryn_parser_cursor end = p->cursor;
            scan_name(&end);
            leaf(p, id, LITRYN_SYNTAX_NAME, end.position - p->cursor.position);
            if (peek(p) != '.' || !name_start(litryn_parser_peek(&p->cursor, 1)))
            {
                break;
            }
            leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
        }
    }
    return finish(p, id);
}

static void single_name(parser *p, size_t parent)
{
    litryn_parser_cursor end = p->cursor;
    scan_name(&end);
    if (end.position == p->cursor.position)
    {
        missing(p, parent, LITRYN_SYNTAX_EXPECT_NAME, 0);
    }
    else
    {
        leaf(p, parent, LITRYN_SYNTAX_NAME, end.position - p->cursor.position);
    }
}

static size_t parse_string(parser *p)
{
    const size_t id = begin(p, LITRYN_SYNTAX_STRING, p->cursor.position);
    litryn_parser_cursor end = p->cursor;
    litryn_parser_advance(&end, 1);
    while (litryn_parser_peek(&end, 0) >= 0 && litryn_parser_newline(&end) == 0 &&
           litryn_parser_peek(&end, 0) != '"')
    {
        const size_t start = end.position;
        const int c = litryn_parser_peek(&end, 0);
        if (c == '\\')
        {
            int escaped;
            bool valid = true;
            litryn_parser_advance(&end, 1);
            escaped = litryn_parser_peek(&end, 0);
            if (escaped == 'u' && litryn_parser_peek(&end, 1) == '{')
            {
                size_t digits = 0;
                litryn_parser_advance(&end, 2);
                while (digit(litryn_parser_peek(&end, 0)) ||
                       (litryn_parser_peek(&end, 0) >= 'a' && litryn_parser_peek(&end, 0) <= 'f') ||
                       (litryn_parser_peek(&end, 0) >= 'A' && litryn_parser_peek(&end, 0) <= 'F'))
                {
                    ++digits;
                    litryn_parser_advance(&end, 1);
                }
                valid = digits >= 1 && digits <= 6 && litryn_parser_peek(&end, 0) == '}';
                if (litryn_parser_peek(&end, 0) == '}')
                {
                    litryn_parser_advance(&end, 1);
                }
            }
            else
            {
                valid = escaped == '"' || escaped == '\\' || escaped == 'n' || escaped == 't';
                if (escaped >= 0 && litryn_parser_newline(&end) == 0)
                {
                    litryn_parser_advance(&end, 1);
                }
            }
            if (!valid)
            {
                diagnose(p, id, LITRYN_SYNTAX_DIAG_STRING_ESCAPE, start, end.position - start);
            }
        }
        else
        {
            litryn_parser_advance(&end, 1);
            if (c < 0x20 || c == 0x7f)
            {
                diagnose(p, id, LITRYN_SYNTAX_DIAG_STRING_BYTE, start, 1);
            }
        }
    }
    if (litryn_parser_peek(&end, 0) == '"')
    {
        litryn_parser_advance(&end, 1);
        leaf(p, id, LITRYN_SYNTAX_TOKEN, end.position - p->cursor.position);
    }
    else
    {
        leaf(p, id, LITRYN_SYNTAX_TOKEN, end.position - p->cursor.position);
        missing(p, id, LITRYN_SYNTAX_EXPECT_BYTE, '"');
    }
    return finish(p, id);
}

static size_t parse_number(parser *p, bool signed_number)
{
    litryn_parser_cursor end = p->cursor;
    litryn_syntax_kind kind = LITRYN_SYNTAX_INTEGER;
    if (signed_number && (litryn_parser_peek(&end, 0) == '-' || litryn_parser_peek(&end, 0) == '+'))
    {
        litryn_parser_advance(&end, 1);
    }
    while (digit(litryn_parser_peek(&end, 0)))
    {
        litryn_parser_advance(&end, 1);
    }
    if (litryn_parser_peek(&end, 0) == '.' && digit(litryn_parser_peek(&end, 1)))
    {
        kind = LITRYN_SYNTAX_DECIMAL;
        litryn_parser_advance(&end, 1);
        while (digit(litryn_parser_peek(&end, 0)))
        {
            litryn_parser_advance(&end, 1);
        }
    }
    if (letter(litryn_parser_peek(&end, 0)))
    {
        kind = LITRYN_SYNTAX_QUANTITY;
        do
        {
            litryn_parser_advance(&end, 1);
        } while (letter(litryn_parser_peek(&end, 0)) || digit(litryn_parser_peek(&end, 0)));
    }
    else if (litryn_parser_peek(&end, 0) == '%')
    {
        kind = LITRYN_SYNTAX_PERCENTAGE;
        litryn_parser_advance(&end, 1);
    }
    return leaf(p, LITRYN_SYNTAX_NONE, kind, end.position - p->cursor.position);
}

static litryn_syntax_kind literal_name_kind(litryn_parser_cursor cursor)
{
    litryn_parser_cursor end = cursor;
    scan_name(&end);
    if (litryn_parser_peek(&end, 0) == '.' && name_start(litryn_parser_peek(&end, 1)))
    {
        return LITRYN_SYNTAX_SYMBOL;
    }
    if (keyword(cursor, "true") || keyword(cursor, "false"))
    {
        return LITRYN_SYNTAX_BOOLEAN;
    }
    if (keyword(cursor, "none"))
    {
        return LITRYN_SYNTAX_NONE_VALUE;
    }
    return LITRYN_SYNTAX_SYMBOL;
}

/* Whether `\\document`, `\\paginate` or `\\page` stands at the cursor: a page's owner. */
static bool page_owner_at(litryn_parser_cursor cursor)
{
    return exact_unqualified_command(cursor, "document", NULL) ||
           exact_unqualified_command(cursor, "paginate", NULL) ||
           exact_unqualified_command(cursor, "page", NULL);
}

/* Whether the name at the cursor is `header` or `footer`. */
static bool text_option_at(litryn_parser_cursor cursor)
{
    const size_t start = cursor.position;
    scan_name(&cursor);
    const size_t length = cursor.position - start;
    return litryn_parser_cursor_seek(&cursor, start) == LITRYN_OK && length == 6 &&
           (litryn_parser_matches(cursor, "header") || litryn_parser_matches(cursor, "footer"));
}

static size_t parse_binding(parser *p)
{
    const binding_context previous = p->binding;
    const size_t id = begin(p, LITRYN_SYNTAX_BINDING, p->cursor.position);
    p->binding = (binding_context){
        .active = true,
        .line = p->cursor.line_start,
        .indentation = p->cursor.indentation,
    };
    single_name(p, id);
    trivia(p, id, false);
    expect_byte(p, id, ':');
    trivia(p, id, false);
    if (sibling(p, p->cursor))
    {
        missing(p, id, LITRYN_SYNTAX_EXPECT_VALUE, 0);
    }
    else
    {
        attach(p, id, parse_value(p));
    }
    p->binding = previous;
    return finish(p, id);
}

/* Recovery consumes a grammar unit, not an arbitrary remainder of the source.
 * Balanced nested value forms retain their structure; unrecognized bytes advance
 * individually until a list synchronizer. Depth fallback bounds malicious input. */
static void recover_unit(parser *p, size_t parent)
{
    if (peek(p) < 0)
    {
        return;
    }
    if (peek(p) == '(' || peek(p) == '{' || peek(p) == '"')
    {
        const size_t start = p->cursor.position;
        const size_t id = begin(p, LITRYN_SYNTAX_ERROR, start);
        attach(p, id, parse_value(p));
        finish(p, id);
        attach(p, parent, id);
        diagnose(p, id, LITRYN_SYNTAX_DIAG_UNEXPECTED, start, p->cursor.position - start);
    }
    else
    {
        unexpected(p, parent, 1);
    }
}

static size_t parse_arguments(parser *p)
{
    size_t id;
    bool need_separator = false;
    const bool texts = p->text == TEXT_VALUE_OPTIONS;
    if (!enter(p, &id))
    {
        return id;
    }
    id = begin(p, LITRYN_SYNTAX_ARGUMENTS, p->cursor.position);
    const bool outer_code = p->cursor.code;
    const bool outer_row = p->cursor.row;
    p->cursor.code = true;
    p->cursor.row = false;
    leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
    open_frame(p, ')');
    while (p->result == LITRYN_OK)
    {
        size_t before;
        trivia(p, id, false);
        if (peek(p) < 0 || peek(p) == ')' || ancestor_closer(p, peek(p)) ||
            (restart(p, &p->cursor) && (need_separator || !lua_value_ahead(p->cursor))))
        {
            break;
        }
        if (closer(peek(p)))
        {
            unexpected(p, id, 1);
            continue;
        }
        if (peek(p) == ',')
        {
            if (!need_separator)
            {
                missing(p, id, LITRYN_SYNTAX_EXPECT_VALUE, 0);
            }
            leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
            need_separator = false;
            continue;
        }
        if (need_separator)
        {
            if (p->cursor.line_prefix && named_ahead(p->cursor))
            {
                missing(p, id, LITRYN_SYNTAX_EXPECT_BYTE, ',');
            }
            else
            {
                recover_unit(p, id);
                continue;
            }
        }
        before = p->cursor.position;
        p->text = TEXT_VALUE_NONE;
        if (named_ahead(p->cursor))
        {
            p->text = texts && text_option_at(p->cursor) ? TEXT_VALUE_OPTION : TEXT_VALUE_NONE;
            attach(p, id, parse_binding(p));
        }
        else
        {
            const size_t arg = begin(p, LITRYN_SYNTAX_POSITIONAL_ARGUMENT, before);
            attach(p, arg, parse_value(p));
            attach(p, id, finish(p, arg));
        }
        need_separator = true;
        if (p->cursor.position == before && p->result == LITRYN_OK)
        {
            recover_unit(p, id);
        }
    }
    close_frame(p, id);
    p->cursor.code = outer_code;
    p->cursor.row = outer_row;
    --p->depth;
    return finish(p, id);
}

/* `[a, b]` is a list (SEQUENCE); `(name: v, ...)` is a record and `()` the empty
 * record; `(1 + 2)` groups arithmetic. A parenthesised value list is not a form. */
static size_t parse_aggregate(parser *p)
{
    size_t id;
    bool record;
    bool separator = false;
    size_t elements = 0;
    size_t first_value = LITRYN_SYNTAX_NONE;
    bool had_comma = false;
    const text_value text = p->text;
    const text_value key = text == TEXT_VALUE_OPTION ? TEXT_VALUE_KEY : TEXT_VALUE_NONE;
    if (!enter(p, &id))
    {
        return id;
    }
    const bool list = peek(p) == '[';
    const int close = list ? ']' : ')';
    id = begin(p, LITRYN_SYNTAX_SEQUENCE, p->cursor.position);
    leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
    open_frame(p, close);
    trivia(p, id, false);
    record = !list && (named_ahead(p->cursor) || peek(p) == ')');
    if (record && p->result == LITRYN_OK)
    {
        node(p, id)->info.kind = LITRYN_SYNTAX_RECORD;
    }
    while (p->result == LITRYN_OK)
    {
        size_t before;
        trivia(p, id, false);
        if (peek(p) < 0 || peek(p) == close || ancestor_closer(p, peek(p)) ||
            (restart(p, &p->cursor) && (separator || record || !lua_value_ahead(p->cursor))))
        {
            break;
        }
        if (closer(peek(p)))
        {
            unexpected(p, id, 1);
            continue;
        }
        if (peek(p) == ',')
        {
            if (!separator)
            {
                missing(p, id, LITRYN_SYNTAX_EXPECT_VALUE, 0);
            }
            leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
            separator = false;
            had_comma = true;
            continue;
        }
        if (separator)
        {
            if (record && p->cursor.line_prefix && named_ahead(p->cursor))
            {
                missing(p, id, LITRYN_SYNTAX_EXPECT_BYTE, ',');
            }
            else
            {
                recover_unit(p, id);
                continue;
            }
        }
        before = p->cursor.position;
        p->text = TEXT_VALUE_NONE;
        if (named_ahead(p->cursor))
        {
            p->text = key;
            const size_t field = parse_binding(p);
            attach(p, id, field);
            if (!record)
            {
                diagnose(p, id, LITRYN_SYNTAX_DIAG_AGGREGATE, before, p->cursor.position - before);
            }
        }
        else
        {
            const size_t value = parse_value(p);
            if (elements == 0)
            {
                first_value = value;
            }
            attach(p, id, value);
            if (record)
            {
                diagnose(p, id, LITRYN_SYNTAX_DIAG_AGGREGATE, before, p->cursor.position - before);
            }
        }
        ++elements;
        separator = true;
        if (before == p->cursor.position && p->result == LITRYN_OK)
        {
            recover_unit(p, id);
        }
    }
    p->text = text;
    /* After a failed allocation `id` may name no node: nothing more is decided. */
    if (!list && !record && p->result == LITRYN_OK)
    {
        if (elements == 1 && !had_comma &&
            (numeric_node(p, first_value) ||
             (first_value != LITRYN_SYNTAX_NONE &&
              node(p, first_value)->info.kind == LITRYN_SYNTAX_ERROR)))
        {
            /* Around a value that was not read (nested too deeply), nothing else is wrong. */
            node(p, id)->info.kind = LITRYN_SYNTAX_GROUP;
        }
        else
        {
            /* Lists are written [a, b]; parentheses hold records and arithmetic. */
            diagnose(p, id, LITRYN_SYNTAX_DIAG_AGGREGATE, node(p, id)->info.start,
                     p->cursor.position - node(p, id)->info.start);
        }
    }
    close_frame(p, id);
    --p->depth;
    return finish(p, id);
}

/* `#0a0ac8`: a colour's red, green and blue, two hexadecimal digits each (LANGUAGE §5). Letters
 * and digits in any other number, or none, are one located error. */
static size_t parse_color(parser *p)
{
    const size_t start = p->cursor.position;
    litryn_parser_cursor end = p->cursor;
    litryn_parser_advance(&end, 1);
    bool digits = true;
    for (int c; digit(c = litryn_parser_peek(&end, 0)) || letter(c);)
    {
        digits = digits && litryn_hexadecimal(c) >= 0;
        litryn_parser_advance(&end, 1);
    }
    const size_t length = end.position - start;
    const bool whole = digits && length == 7;
    const size_t id =
        leaf(p, LITRYN_SYNTAX_NONE, whole ? LITRYN_SYNTAX_COLOR : LITRYN_SYNTAX_ERROR, length);
    if (!whole)
    {
        diagnose(p, id, LITRYN_SYNTAX_DIAG_COLOR_DIGITS, start, length);
    }
    return id;
}

static size_t parse_value_atom(parser *p)
{
    size_t id;
    int c;
    if (!enter(p, &id))
    {
        return id;
    }
    c = peek(p);
    if (c == '"')
    {
        id = parse_string(p);
    }
    else if (digit(c) || ((c == '+' || c == '-') && digit(litryn_parser_peek(&p->cursor, 1))))
    {
        id = parse_number(p, true);
    }
    else if (c == '#')
    {
        id = parse_color(p);
    }
    else if (c == '{')
    {
        /* Text in braces is no value but a header's or footer's (LANGUAGE §12): elsewhere retained
         * and located for recovery. */
        const size_t start = p->cursor.position;
        const bool text = p->text == TEXT_VALUE_OPTION || p->text == TEXT_VALUE_KEY;
        id = parse_content(p, false);
        if (!text)
        {
            diagnose(p, id, LITRYN_SYNTAX_DIAG_CONTENT_VALUE, start, p->cursor.position - start);
        }
    }
    else if (c == '[' && literal_ahead(p, p->cursor))
    {
        id = parse_literal(p, true, false);
    }
    else if (c == '\\' && letter(litryn_parser_peek(&p->cursor, 1)))
    {
        p->value_call = true;
        id = parse_construct(p); /* A call as a value: \lua{...}, \ellipse(...), ... */
    }
    else if (c == '(' || c == '[')
    {
        id = parse_aggregate(p); /* [[ and [=[ were taken as literal groups above. */
    }
    else if (name_start(c))
    {
        litryn_syntax_kind kind = literal_name_kind(p->cursor);
        if (kind != LITRYN_SYNTAX_SYMBOL)
        {
            litryn_parser_cursor end = p->cursor;
            scan_name(&end);
            id = leaf(p, LITRYN_SYNTAX_NONE, kind, end.position - p->cursor.position);
        }
        else
        {
            id = begin(p, LITRYN_SYNTAX_SYMBOL, p->cursor.position);
            attach(p, id, qualified_name(p));
            finish(p, id);
        }
    }
    else if (value_boundary(p, &p->cursor))
    {
        id = missing(p, LITRYN_SYNTAX_NONE, LITRYN_SYNTAX_EXPECT_VALUE, 0);
    }
    else
    {
        const size_t start = p->cursor.position;
        id = leaf(p, LITRYN_SYNTAX_NONE, LITRYN_SYNTAX_ERROR, 1);
        diagnose(p, id, LITRYN_SYNTAX_DIAG_UNEXPECTED, start, 1);
    }
    --p->depth;
    return id;
}

static bool numeric_node(parser *p, size_t id)
{
    if (p->result != LITRYN_OK || id == LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    const litryn_syntax_kind kind = node(p, id)->info.kind;
    return kind == LITRYN_SYNTAX_INTEGER || kind == LITRYN_SYNTAX_DECIMAL ||
           kind == LITRYN_SYNTAX_QUANTITY || kind == LITRYN_SYNTAX_PERCENTAGE ||
           kind == LITRYN_SYNTAX_GROUP || kind == LITRYN_SYNTAX_UNARY ||
           kind == LITRYN_SYNTAX_BINARY;
}

/* An expression operand: a number, a name a schema may resolve, or a call whose result may be a
 * value (`\\gutter(2) + 1mm`). A lone name or call is still itself, and `(name)` is no group:
 * only arithmetic makes either an operand. */
static bool operand_node(parser *p, size_t id)
{
    if (numeric_node(p, id) || p->result != LITRYN_OK || id == LITRYN_SYNTAX_NONE)
    {
        return numeric_node(p, id);
    }
    const litryn_syntax_kind kind = node(p, id)->info.kind;
    return kind == LITRYN_SYNTAX_SYMBOL || kind == LITRYN_SYNTAX_CONSTRUCT;
}

/* A numeric expression is the only executable-looking authored value grammar.
 * Left chains are iterative; recursion follows precedence and the depth guard. */
static size_t parse_quantity(parser *p, unsigned int minimum)
{
    size_t id;
    if (!enter(p, &id))
    {
        return id;
    }
    if ((peek(p) == '+' || peek(p) == '-') && !digit(litryn_parser_peek(&p->cursor, 1)))
    {
        id = begin(p, LITRYN_SYNTAX_UNARY, p->cursor.position);
        leaf(p, id, LITRYN_SYNTAX_OPERATOR, 1);
        trivia(p, id, false);
        const size_t operand = parse_quantity(p, 3);
        attach(p, id, operand);
        if (!operand_node(p, operand) && p->result == LITRYN_OK)
        {
            diagnose(p, id, LITRYN_SYNTAX_DIAG_QUANTITY_OPERAND, node(p, id)->info.start,
                     p->cursor.position - node(p, id)->info.start);
        }
        finish(p, id);
    }
    else
    {
        id = parse_value_atom(p);
    }
    while (p->result == LITRYN_OK && operand_node(p, id))
    {
        const litryn_parser_cursor look = after_trivia(p, false);
        const int byte = litryn_parser_peek(&look, 0);
        const unsigned int precedence = byte == '+' || byte == '-'   ? 1u
                                        : byte == '*' || byte == '/' ? 2u
                                                                     : 0u;
        if (precedence == 0 || precedence < minimum || value_boundary(p, &look))
        {
            break;
        }
        const size_t parent = begin(p, LITRYN_SYNTAX_BINARY, node(p, id)->info.start);
        /* A binary `+` or `-` needs spaces around it (LANGUAGE §2, §12 "Values"). */
        const int next = litryn_parser_peek(&look, 1);
        const bool spaced =
            precedence != 1 ||
            (look.position > p->cursor.position &&
             (next == ' ' || next == '\t' || next == '\n' || next == '\r' || next < 0));
        attach(p, parent, id);
        trivia(p, parent, false);
        if (!spaced)
        {
            diagnose(p, parent, LITRYN_SYNTAX_DIAG_OPERATOR_SPACING, look.position, 1);
        }
        /* `3 -- note` is a mistaken comment, not subtraction of a negated name. */
        const bool dashes = byte == '-' && litryn_parser_peek(&look, 1) == '-' &&
                            !digit(litryn_parser_peek(&look, 2));
        if (dashes)
        {
            diagnose(p, parent, LITRYN_SYNTAX_DIAG_QUANTITY_OPERAND, look.position, 2);
        }
        leaf(p, parent, LITRYN_SYNTAX_OPERATOR, 1);
        trivia(p, parent, false);
        const size_t operand = parse_quantity(p, precedence + 1);
        attach(p, parent, operand);
        if (!operand_node(p, operand) && p->result == LITRYN_OK)
        {
            diagnose(p, parent, LITRYN_SYNTAX_DIAG_QUANTITY_OPERAND, node(p, operand)->info.start,
                     node(p, operand)->info.length);
        }
        id = finish(p, parent);
    }
    --p->depth;
    return id;
}

static size_t parse_value(parser *p)
{
    return parse_quantity(p, 0);
}

/* Opaque boundary scanner audited against the pinned LuaJIT lexer.
 * No Lua AST, decoding, execution or payload copy.
 * Long-bracket levels and table depth are bounded by consumed source bytes. */
static bool lua_long_delimiter(litryn_parser_cursor cursor, int bracket, size_t *out_level,
                               size_t *out_width)
{
    if (litryn_parser_peek(&cursor, 0) != bracket)
    {
        return false;
    }
    const size_t start = cursor.position;
    litryn_parser_advance(&cursor, 1);
    size_t level = 0;
    while (litryn_parser_peek(&cursor, 0) == '=')
    {
        ++level;
        litryn_parser_advance(&cursor, 1);
    }
    if (litryn_parser_peek(&cursor, 0) != bracket)
    {
        return false;
    }
    *out_level = level;
    *out_width = cursor.position - start + 1;
    return true;
}

static bool lua_space(int byte)
{
    return byte == ' ' || (byte >= '\t' && byte <= '\r');
}

static size_t parse_lua_body(parser *p)
{
    const size_t id = begin(p, LITRYN_SYNTAX_LUA_BODY, p->cursor.position);
    leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
    litryn_parser_cursor scan = p->cursor;
    size_t tables = 0;
    size_t long_level = 0;
    size_t quote_start = 0;
    int quote = 0;
    bool long_region = false;
    bool short_comment = false;
    bool closed = false;
    /* LuaJIT lj_lex_setup: preambles are relative to the payload, not the file.
     * Source remains untouched, including a BOM split across storage pieces. */
    if (litryn_parser_peek(&scan, 0) == 0xef && litryn_parser_peek(&scan, 1) == 0xbb &&
        litryn_parser_peek(&scan, 2) == 0xbf)
    {
        litryn_parser_advance(&scan, 3);
    }
    if (litryn_parser_peek(&scan, 0) == '#')
    {
        short_comment = true;
    }
    while (p->result == LITRYN_OK && litryn_parser_peek(&scan, 0) >= 0)
    {
        const int byte = litryn_parser_peek(&scan, 0);
        size_t level;
        size_t width;
        if (long_region)
        {
            if (byte == ']' && lua_long_delimiter(scan, ']', &level, &width) && level == long_level)
            {
                litryn_parser_advance(&scan, width);
                long_region = false;
            }
            else
            {
                litryn_parser_advance(&scan, 1);
            }
        }
        else if (short_comment)
        {
            if (litryn_parser_newline(&scan) != 0)
            {
                short_comment = false;
            }
            litryn_parser_advance(&scan, 1);
        }
        else if (quote != 0)
        {
            if (byte == quote)
            {
                quote = 0;
                litryn_parser_advance(&scan, 1);
            }
            else if (byte == '\\')
            {
                litryn_parser_advance(&scan, 1);
                const int escaped = litryn_parser_peek(&scan, 0);
                if (escaped == 'z')
                {
                    litryn_parser_advance(&scan, 1);
                    while (lua_space(litryn_parser_peek(&scan, 0)))
                    {
                        litryn_parser_advance(&scan, 1);
                    }
                }
                else if (escaped >= 0)
                {
                    litryn_parser_advance(&scan, 1);
                    const int next = litryn_parser_peek(&scan, 0);
                    if ((escaped == '\r' && next == '\n') || (escaped == '\n' && next == '\r'))
                    {
                        litryn_parser_advance(&scan, 1);
                    }
                }
            }
            else if (litryn_parser_newline(&scan) != 0)
            {
                diagnose(p, id, LITRYN_SYNTAX_DIAG_LUA_STRING, quote_start,
                         scan.position - quote_start);
                quote = 0;
                litryn_parser_advance(&scan, litryn_parser_newline(&scan));
            }
            else
            {
                litryn_parser_advance(&scan, 1);
            }
        }
        else if (byte == '"' || byte == '\'')
        {
            quote = byte;
            quote_start = scan.position;
            litryn_parser_advance(&scan, 1);
        }
        else if (litryn_parser_matches(scan, "--"))
        {
            litryn_parser_advance(&scan, 2);
            if (lua_long_delimiter(scan, '[', &long_level, &width))
            {
                long_region = true;
                litryn_parser_advance(&scan, width);
            }
            else
            {
                short_comment = true;
            }
        }
        else if (byte == '[' && lua_long_delimiter(scan, '[', &long_level, &width))
        {
            long_region = true;
            litryn_parser_advance(&scan, width);
        }
        else if (byte == '{')
        {
            if (tables == SIZE_MAX)
            {
                p->result = LITRYN_ERROR_OVERFLOW;
                break;
            }
            ++tables;
            litryn_parser_advance(&scan, 1);
        }
        else if (byte == '}')
        {
            if (tables == 0)
            {
                closed = true;
                break;
            }
            --tables;
            litryn_parser_advance(&scan, 1);
        }
        else
        {
            litryn_parser_advance(&scan, 1);
        }
    }
    if (quote != 0)
    {
        diagnose(p, id, LITRYN_SYNTAX_DIAG_LUA_STRING, quote_start, scan.position - quote_start);
    }
    if (scan.position != p->cursor.position)
    {
        leaf(p, id, LITRYN_SYNTAX_LUA_PAYLOAD, scan.position - p->cursor.position);
    }
    if (closed)
    {
        leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
    }
    else
    {
        missing(p, id, LITRYN_SYNTAX_EXPECT_BYTE, '}');
    }
    return finish(p, id);
}

/* A literal opener is [ + N = + [. Lookahead through every examined byte is a
 * dependency of the owner, exactly like the brace test at an attachment point. */
static bool literal_ahead(parser *p, litryn_parser_cursor cursor)
{
    size_t level = 0;
    size_t width = 0;
    const bool found = lua_long_delimiter(cursor, '[', &level, &width);
    if (litryn_parser_peek(&cursor, 0) == '[')
    {
        litryn_parser_advance(&cursor, 1);
        while (litryn_parser_peek(&cursor, 0) == '=')
        {
            litryn_parser_advance(&cursor, 1);
        }
    }
    lookahead_dependency(p, cursor.position);
    return found;
}

/* What a line of a literal's body is read by: the braces open there or the level of the brackets
 * round it, whether it is a listing's, a \\verbatim's, and whether a line ending follows the
 * opener. Its restart point states that, `open` in place of the delimiters round it, and nothing of
 * what stands round the literal (literal_point). */
typedef struct literal_body
{
    size_t open;
    bool brackets, listing, opener_line;
} literal_body;

static litryn_syntax_checkpoint literal_point(const parser *p, const literal_body *body,
                                              size_t start)
{
    const litryn_syntax_checkpoint here = checkpoint(p, false, start, CONTENT_FLOW_LITERAL);
    return (litryn_syntax_checkpoint){.indentation = here.indentation,
                                      .lookahead_dependency = here.lookahead_dependency,
                                      .lookahead_reach = here.lookahead_reach,
                                      .closers = {body->open},
                                      .previous = here.previous,
                                      .flow = (unsigned char)(CONTENT_FLOW_LITERAL +
                                                              body->brackets + 2 * body->listing +
                                                              4 * body->opener_line),
                                      .line_start = here.line_start,
                                      .line_prefix = here.line_prefix,
                                      .content_start = here.content_start};
}

static literal_body literal_at(const litryn_syntax_checkpoint *c)
{
    const unsigned how = c->flow - (unsigned)CONTENT_FLOW_LITERAL;
    return (literal_body){.open = (size_t)c->closers[0],
                          .brackets = (how & 1u) != 0,
                          .listing = (how & 2u) != 0,
                          .opener_line = (how & 4u) != 0};
}

bool litryn_syntax_listing(const litryn_syntax_tree *t, size_t entry)
{
    const litryn_syntax_record *const literal = litryn_syntax_record_at(t, entry);
    const size_t depth = literal->as.node.depth + 2;
    const litryn_syntax_checkpoint *line = NULL;
    /* Of its last line, one or two records before the closer. */
    for (size_t at = entry + literal->as.node.entries; line == NULL && at > entry + 1;)
    {
        at = litryn_blocks_find_previous_minimum(&t->records, at, depth);
        line = litryn_syntax_checkpoint_at(t, at);
    }
    return line != NULL && literal_at(line).listing;
}

/* The width of the closer of the literal at `cursor`, which only braces nest in; 0 for none. */
static size_t literal_closer(litryn_parser_cursor cursor, const literal_body *body)
{
    size_t level = 0;
    size_t width = 0;
    if (!body->brackets)
    {
        return litryn_parser_peek(&cursor, 0) == '}' && body->open == 0;
    }
    return lua_long_delimiter(cursor, ']', &level, &width) && level == body->open ? width : 0;
}

/* The spaces and tabs from `cursor`, where a line begins, up to the literal's closer where nothing
 * else stands before it and the closer has the line ending before them: any for a listing, none for
 * another, whose closer has it where one follows its opener too. SIZE_MAX for a line of text. */
static size_t closing_line(parser *p, litryn_parser_cursor cursor, const literal_body *body)
{
    const size_t start = cursor.position;
    scan_horizontal(&cursor);
    lookahead_dependency(p, cursor.position);
    const size_t blank = cursor.position - start;
    return literal_closer(cursor, body) && (body->listing || (body->opener_line && blank == 0))
               ? blank
               : SIZE_MAX;
}

/* One line of a literal's body, which began at byte `start`, with its line ending, up to the closer
 * at most: text, but for what of its end is the closer's (FRONTEND "Literal groups"). A restart
 * point stands at it, as at a child of a Content body. */
static void literal_line(parser *p, size_t id, size_t start, literal_body *body)
{
    const size_t before = p->result == LITRYN_OK ? node(p, id)->last_child : LITRYN_SYNTAX_NONE;
    const size_t point = add_restart_point(p, literal_point(p, body, start));
    litryn_parser_cursor scan = p->cursor;
    const size_t from = scan.position;
    size_t closing = from == start && body->listing && body->opener_line
                         ? closing_line(p, scan, body)
                         : SIZE_MAX;
    size_t newline = 0;
    while (closing == SIZE_MAX && litryn_parser_peek(&scan, 0) >= 0 && newline == 0 &&
           literal_closer(scan, body) == 0)
    {
        const int byte = litryn_parser_peek(&scan, 0);
        newline = litryn_parser_newline(&scan);
        if (newline == 0)
        {
            body->open += !body->brackets && byte == '{';
            body->open -= !body->brackets && byte == '}';
            litryn_parser_advance(&scan, 1);
            litryn_parser_text(&scan);
        }
    }
    size_t text = scan.position - from;
    if (newline != 0)
    {
        litryn_parser_advance(&scan, newline);
        closing = closing_line(p, scan, body);
        text += closing == SIZE_MAX ? newline : 0;
        closing += closing == SIZE_MAX ? 0 : newline;
    }
    if (text != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_LITERAL_PAYLOAD, text);
    }
    if (closing != SIZE_MAX && closing != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, closing);
    }
    if (p->result == LITRYN_OK)
    {
        const size_t first =
            before == LITRYN_SYNTAX_NONE ? node(p, id)->first_child : node(p, before)->next_sibling;
        node(p, first)->checkpoint = point;
    }
}

/* A literal body: the text in braces, which only nest there, or for `brackets` in long brackets, up
 * to the first closer of their level: no command, escape or comment. It is read a line at a time;
 * without a closer it goes on to the end of input. `listing`: a \\verbatim's. */
static size_t parse_literal(parser *p, bool brackets, bool listing)
{
    literal_body body = {.brackets = brackets, .listing = listing};
    size_t width = 1;
    const size_t opener = p->cursor.position;
    const size_t id = begin(p, LITRYN_SYNTAX_LITERAL, opener);
    if (brackets && !lua_long_delimiter(p->cursor, '[', &body.open, &width))
    {
        p->result = LITRYN_ERROR_INVALID_ARGUMENT;
        return id;
    }
    leaf(p, id, LITRYN_SYNTAX_TOKEN, width);
    const size_t newline = p->result == LITRYN_OK ? litryn_parser_newline(&p->cursor) : 0;
    if (newline != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, newline);
        body.opener_line = true;
    }
    const size_t start = p->cursor.position;
    const size_t outer_checkpoint = p->checkpoint_start;
    while (peek(p) >= 0 && literal_closer(p->cursor, &body) == 0)
    {
        litryn_syntax_checkpoint past;
        const size_t kept = take_children(p, id, literal_point(p, &body, start), &past);
        if (kept == 0)
        {
            literal_line(p, id, start, &body);
        }
        else
        {
            restore_cursor(p, p->cursor.position + kept, past);
            body.open = literal_at(&past).open;
        }
    }
    p->checkpoint_start = outer_checkpoint;
    closes_here(p, id);
    const size_t closer = p->result == LITRYN_OK ? literal_closer(p->cursor, &body) : 0;
    if (closer != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_TOKEN, closer);
    }
    else if (p->result == LITRYN_OK)
    {
        const size_t absent = begin(p, LITRYN_SYNTAX_MISSING, p->cursor.position);
        if (p->result == LITRYN_OK)
        {
            node(p, absent)->info.flags = LITRYN_SYNTAX_FLAG_MISSING;
            node(p, absent)->info.expected = LITRYN_SYNTAX_EXPECT_BYTE;
            node(p, absent)->info.expected_byte = brackets ? ']' : '}';
            attach(p, id, absent);
            diagnose(p, id, LITRYN_SYNTAX_DIAG_UNTERMINATED_LITERAL, opener, width);
        }
    }
    return finish(p, id);
}

/* Commands whose braced body is literal: braces only nest, nothing else is markup. */
static bool brace_literal_at(litryn_parser_cursor cursor)
{
    return exact_unqualified_command(cursor, "verb", NULL) ||
           exact_unqualified_command(cursor, "verbatim", NULL) ||
           exact_unqualified_command(cursor, "equation", NULL);
}

/* Only a braced body can reach across spaces, tabs and one physical line ending.
 * A failed probe leaves those bytes in the surrounding text. Remember the tested
 * boundary so an edit there reconsiders the command even across a checkpoint. */
static bool braced_body_ahead(parser *p, litryn_parser_cursor cursor)
{
    const int first = litryn_parser_peek(&cursor, 0);
    if (!horizontal(first) && first != '\n' && first != '\r')
    {
        return first == '{';
    }
    scan_horizontal(&cursor);
    const size_t newline = litryn_parser_newline(&cursor);
    if (newline)
    {
        litryn_parser_advance(&cursor, newline);
        scan_horizontal(&cursor);
    }
    lookahead_dependency(p, cursor.position);
    return litryn_parser_peek(&cursor, 0) == '{';
}

/* Count direct inputs only. Each opened group uses the ordinary content parser;
 * sibling inputs do not consume another recursive activation. */
static size_t content_arguments(parser *p, size_t owner, content_flow flow, size_t count,
                                size_t limit, bool lua, bool code, bool brace_literal, bool listing,
                                bool row, bool inline_text)
{
    while (p->result == LITRYN_OK && (limit == 0 || count < limit))
    {
        litryn_parser_cursor look = p->cursor;
        const bool literal =
            !(lua && count == 0) && litryn_parser_peek(&look, 0) == '[' && literal_ahead(p, look);
        if (!literal && !braced_body_ahead(p, look))
        {
            break;
        }
        trivia(p, owner, false);
        p->body_code = code && !literal && !brace_literal && !(lua && count == 0);
        p->body_row = row && !literal && !brace_literal;
        p->body_inline = inline_text && !literal && !brace_literal;
        const size_t group = literal || brace_literal ? parse_literal(p, literal, listing)
                             : lua && count == 0      ? parse_lua_body(p)
                                                      : parse_content_flow(p, false, flow);
        attach(p, owner, group);
        if (count >= limit && p->result == LITRYN_OK)
        {
            diagnose(p, owner, LITRYN_SYNTAX_DIAG_CONTENT_COUNT, node(p, group)->info.start,
                     node(p, group)->info.length);
        }
        ++count; /* Bounded by the allocated node count. */
    }
    return count;
}

static size_t parse_construct(parser *p)
{
    litryn_parser_cursor name_end;
    /* A call written as an option value (`for: \\emph`). */
    const bool value_call = p->value_call;
    p->value_call = false;
    const litryn_syntax_kind core = explicit_core_kind_at(p->cursor, &name_end);
    /* As a value with no body (`for: \\emph`), emphasis is named like any command. */
    if (core != LITRYN_SYNTAX_SOURCE && !value_call)
    {
        return parse_formatting(p, core, name_end, CONTENT_FLOW_PRESENTATION);
    }
    size_t id;
    const size_t previous_indent = p->construct_indent;
    const litryn_parser_cursor name = p->cursor;
    const content_flow body_flow = command_body_flow(p->cursor);
    const text_value text = p->text;
    const text_value options = page_owner_at(p->cursor) ? TEXT_VALUE_OPTIONS : TEXT_VALUE_NONE;
    const bool parts_body = parts_body_at(p->cursor);
    /* A `|` directly in a \\row's body ends a cell (LANGUAGE §8): by the built-in name only. */
    const bool row_body = exact_unqualified_command(p->cursor, "row", NULL);
    const bool inline_body = inline_body_at(p->cursor);
    const bool brace_literal_body = brace_literal_at(p->cursor);
    const bool listing_body = exact_unqualified_command(p->cursor, "verbatim", NULL);
    litryn_parser_cursor look;
    if (!enter(p, &id))
    {
        return id;
    }
    id = begin(p, LITRYN_SYNTAX_CONSTRUCT, p->cursor.position);
    p->construct_indent = p->cursor.indentation;
    const bool lua = lua_value_ahead(p->cursor);
    /* A \command's one optional body is Lua, read with Lua's own rules like \lua's. */
    const bool lua_body = lua || exact_unqualified_command(p->cursor, "command", NULL);
    /* A text atom written as a value is named like any command: only text holds a space or break.
     */
    const bool space = !value_call && exact_unqualified_command(p->cursor, "space", NULL);
    /* `\\tab` is a tab character (LANGUAGE §4): an explicit space that takes no kind. */
    const bool tab = !value_call && exact_unqualified_command(p->cursor, "tab", NULL);
    const bool hard_break = !value_call && exact_unqualified_command(p->cursor, "newline", NULL);
    const bool blankline = !value_call && exact_unqualified_command(p->cursor, "blankline", NULL);
    const bool bodiless = bodiless_at(p->cursor);
    size_t space_arguments = LITRYN_SYNTAX_NONE;
    size_t content_count = 0;
    const size_t diagnostic_start = p->tree->diagnostics.length;
    if ((space || tab || hard_break) && p->result == LITRYN_OK)
    {
        node(p, id)->info.kind = hard_break ? LITRYN_SYNTAX_NEWLINE : LITRYN_SYNTAX_SPACE;
    }
    leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
    attach(p, id, qualified_name(p));
    if (lua && p->result == LITRYN_OK)
    {
        node(p, id)->info.kind = LITRYN_SYNTAX_LUA;
    }
    look = p->cursor;
    if (litryn_parser_peek(&look, 0) == '(')
    {
        trivia(p, id, false);
        p->text = options;
        const size_t args = parse_arguments(p);
        p->text = text;
        attach(p, id, args);
        space_arguments = args;
        if (lua && p->result == LITRYN_OK)
        {
            for (size_t child = node(p, args)->first_child; child != LITRYN_SYNTAX_NONE;
                 child = node(p, child)->next_sibling)
            {
                const litryn_syntax_kind kind = node(p, child)->info.kind;
                if (kind != LITRYN_SYNTAX_TOKEN && kind != LITRYN_SYNTAX_TRIVIA &&
                    kind != LITRYN_SYNTAX_COMMENT)
                {
                    diagnose(p, id, LITRYN_SYNTAX_DIAG_LUA_HEADER, node(p, args)->info.start,
                             node(p, args)->info.length);
                    break;
                }
            }
        }
    }
    /* At most one body (LANGUAGE §12); a later group is the surrounding text's. */
    const size_t limit = bodiless ? 0 : 1;
    content_count = content_arguments(p, id, body_flow, 0, limit, lua_body, parts_body,
                                      brace_literal_body, listing_body, row_body, inline_body);
    /* As a value with no body (`for: \\heading`) a command is named. */
    if (content_count == 0 && (lua || (!value_call && bodied_at(name))))
    {
        missing(p, id, LITRYN_SYNTAX_EXPECT_BYTE, '{');
    }
    if ((space || tab || hard_break || blankline) && p->result == LITRYN_OK)
    {
        /* An atom with any problem of its own (a body it does not take included) lowers as
         * invalid content, never as a live space, break or marker. */
        bool invalid = p->tree->diagnostics.length != diagnostic_start;
        size_t unknown = LITRYN_SYNTAX_NONE; /* A kind that is not one, if alone at fault. */
        if (space_arguments != LITRYN_SYNTAX_NONE)
        {
            size_t kinds = 0;
            for (size_t child = node(p, space_arguments)->first_child; child != LITRYN_SYNTAX_NONE;
                 child = node(p, child)->next_sibling)
            {
                const litryn_syntax_kind kind = node(p, child)->info.kind;
                const size_t named = space ? space_kind_node(p, child) : LITRYN_SYNTAX_NONE;
                if (named != LITRYN_SYNTAX_NONE && kinds++ == 0)
                {
                    /* `\\space(thin)` or `\\space(kind: thin)`: one kind (LANGUAGE §2). */
                    if (!space_kind(p->cursor, node(p, named)->info.start,
                                    node(p, named)->info.length))
                    {
                        unknown = named;
                    }
                }
                else if (kind != LITRYN_SYNTAX_TOKEN && kind != LITRYN_SYNTAX_TRIVIA &&
                         kind != LITRYN_SYNTAX_COMMENT)
                {
                    invalid = true;
                }
            }
        }
        if (!invalid && content_count == 0 && unknown != LITRYN_SYNTAX_NONE)
        {
            diagnose(p, id, LITRYN_SYNTAX_DIAG_SPACE_KIND, node(p, unknown)->info.start,
                     node(p, unknown)->info.length);
        }
        if (invalid && content_count == 0)
        {
            /* Diagnose after ordinary recovery has retained all actual descendants. */
            diagnose(p, id, LITRYN_SYNTAX_DIAG_UNEXPECTED, node(p, id)->info.start,
                     p->cursor.position - node(p, id)->info.start);
        }
    }
    p->construct_indent = previous_indent;
    --p->depth;
    return finish(p, id);
}

static size_t space_kind_node(parser *p, size_t argument)
{
    const litryn_syntax_kind kind = node(p, argument)->info.kind;
    if (kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT)
    {
        return argument;
    }
    if (kind != LITRYN_SYNTAX_BINDING)
    {
        return LITRYN_SYNTAX_NONE;
    }
    size_t name = LITRYN_SYNTAX_NONE;
    size_t value = LITRYN_SYNTAX_NONE;
    for (size_t child = node(p, argument)->first_child; child != LITRYN_SYNTAX_NONE;
         child = node(p, child)->next_sibling)
    {
        const litryn_syntax_kind k = node(p, child)->info.kind;
        if (k == LITRYN_SYNTAX_NAME && name == LITRYN_SYNTAX_NONE)
        {
            name = child;
        }
        else if (k != LITRYN_SYNTAX_TOKEN && k != LITRYN_SYNTAX_TRIVIA &&
                 k != LITRYN_SYNTAX_COMMENT)
        {
            value = child;
        }
    }
    litryn_parser_cursor cursor = p->cursor;
    if (name == LITRYN_SYNTAX_NONE || value == LITRYN_SYNTAX_NONE ||
        node(p, name)->info.length != 4 ||
        litryn_parser_cursor_seek(&cursor, node(p, name)->info.start) != LITRYN_OK ||
        litryn_parser_peek(&cursor, 0) != 'k' || litryn_parser_peek(&cursor, 1) != 'i' ||
        litryn_parser_peek(&cursor, 2) != 'n' || litryn_parser_peek(&cursor, 3) != 'd')
    {
        return LITRYN_SYNTAX_NONE;
    }
    return value;
}

/* Inline maths: the payload is read in backslash pairs, so \\ never closes it,
 * and braces nest. It ends at the first unpaired \). Unterminated maths stops
 * before a blank line, end of input or an unmatched } so it never swallows its
 * enclosing body, and is diagnosed. */
static size_t parse_inline_math(parser *p)
{
    const size_t start = p->cursor.position;
    const size_t id = begin(p, LITRYN_SYNTAX_MATH, start);
    leaf(p, id, LITRYN_SYNTAX_TOKEN, 2);
    litryn_parser_cursor end = p->cursor;
    size_t depth = 0;
    bool closed = false;
    for (;;)
    {
        const int byte = litryn_parser_peek(&end, 0);
        if (byte < 0)
        {
            break;
        }
        if (byte == '\\')
        {
            if (litryn_parser_peek(&end, 1) == ')')
            {
                closed = true;
                break;
            }
            if (litryn_parser_peek(&end, 1) < 0)
            {
                litryn_parser_advance(&end, 1);
                break;
            }
            litryn_parser_advance(&end, 2);
            continue;
        }
        if (byte == '}' && depth == 0)
        {
            break;
        }
        const size_t newline = litryn_parser_newline(&end);
        if (newline != 0)
        {
            litryn_parser_cursor next = end;
            litryn_parser_advance(&next, newline);
            scan_horizontal(&next);
            if (litryn_parser_newline(&next) != 0 || litryn_parser_peek(&next, 0) < 0)
            {
                break; /* A blank line ends the paragraph, and any unclosed maths. */
            }
            litryn_parser_advance(&end, newline);
            continue;
        }
        depth = byte == '{' ? depth + 1 : byte == '}' ? depth - 1 : depth;
        litryn_parser_advance(&end, 1);
    }
    if (end.position > p->cursor.position)
    {
        leaf(p, id, LITRYN_SYNTAX_MATH_PAYLOAD, end.position - p->cursor.position);
    }
    if (closed)
    {
        leaf(p, id, LITRYN_SYNTAX_TOKEN, 2);
    }
    else
    {
        const size_t gap = missing(p, id, LITRYN_SYNTAX_EXPECT_BYTE, ')');
        (void)gap;
        diagnose(p, id, LITRYN_SYNTAX_DIAG_UNTERMINATED_MATH, start, p->cursor.position - start);
    }
    return finish(p, id);
}

static size_t parse_prose_escape(parser *p)
{
    const size_t start = p->cursor.position;
    const int escaped = litryn_parser_peek(&p->cursor, 1);
    const size_t length = escaped >= 0 && escaped != '\r' && escaped != '\n' ? 2u : 1u;
    const size_t id = leaf(p, LITRYN_SYNTAX_NONE, LITRYN_SYNTAX_PROSE_ESCAPE, length);
    if (length == 1u || !punctuation(escaped))
    {
        const bool panic = p->panic;
        diagnose(p, id, LITRYN_SYNTAX_DIAG_PROSE_ESCAPE, start, length);
        p->panic = panic;
    }
    return id;
}

/* The start of a line: its spaces and tabs end at `first_non_h`, and a blank line has nothing
 * else before its newline (newline_length, 0 at the input's end). */
typedef struct line_head
{
    size_t start;
    size_t first_non_h;
    size_t newline_length;
    bool blank;
} line_head;

typedef enum content_block_kind
{
    CONTENT_BLOCK_PARAGRAPH = 0,
    CONTENT_BLOCK_BLANK
} content_block_kind;

/* Reads no further than the first byte that is not a space or tab: a paragraph of many
 * constructs asks at each, and its lines may be long. */
static line_head inspect_line(const parser *p, litryn_parser_cursor cursor)
{
    line_head line = {.start = cursor.position};
    int byte = litryn_parser_peek(&cursor, 0);
    while (byte == ' ' || byte == '\t')
    {
        litryn_parser_advance(&cursor, 1);
        byte = litryn_parser_peek(&cursor, 0);
    }
    line.first_non_h = cursor.position;
    p->tree->line_bytes += line.first_non_h - line.start + 1;
    line.newline_length = litryn_parser_newline(&cursor);
    line.blank = byte < 0 || line.newline_length != 0;
    return line;
}

/* Whether the cursor stands where a paragraph ends: at a blank line, or at the line end before
 * one. An unclosed inline body ends there (LANGUAGE "Problems and their stand-ins"). */
static bool paragraph_end_at(const parser *p)
{
    litryn_parser_cursor next = p->cursor;
    if (next.position != next.line_start)
    {
        const size_t newline = litryn_parser_newline(&next);
        if (newline == 0)
        {
            return false;
        }
        litryn_parser_advance(&next, newline);
    }
    return litryn_parser_peek(&next, 0) >= 0 && inspect_line(p, next).blank;
}

static content_block_kind inspect_block(parser *p)
{
    return inspect_line(p, p->cursor).blank ? CONTENT_BLOCK_BLANK : CONTENT_BLOCK_PARAGRAPH;
}

static size_t block_command_prefix(litryn_parser_cursor cursor)
{
    const size_t start = cursor.position;
    scan_horizontal(&cursor);
    if (command_flow_at(cursor) != COMMAND_FLOW_BLOCK)
    {
        return SIZE_MAX;
    }
    return cursor.position - start;
}

static size_t parse_formatting(parser *p, litryn_syntax_kind kind, litryn_parser_cursor name_end,
                               content_flow flow)
{
    size_t id;
    const size_t previous_indent = p->construct_indent;
    const binding_context previous_binding = p->binding;
    if (!enter(p, &id))
    {
        return id;
    }
    id = begin(p, kind, p->cursor.position);
    p->construct_indent = p->cursor.indentation;
    litryn_parser_cursor open_end = name_end;
    if (open_end.position == name_end.position && litryn_parser_peek(&open_end, 0) == '{')
    {
        litryn_parser_advance(&open_end, 1);
        leaf(p, id, LITRYN_SYNTAX_TOKEN, open_end.position - p->cursor.position);
    }
    else
    {
        leaf(p, id, LITRYN_SYNTAX_TOKEN, name_end.position - p->cursor.position);
        if (litryn_parser_peek(&open_end, 0) == '(')
        {
            trivia(p, id, false);
            const size_t args = parse_arguments(p);
            attach(p, id, args);
            if (p->result == LITRYN_OK)
            {
                for (size_t child = node(p, args)->first_child; child != LITRYN_SYNTAX_NONE;
                     child = node(p, child)->next_sibling)
                {
                    const litryn_syntax_kind child_kind = node(p, child)->info.kind;
                    if (child_kind != LITRYN_SYNTAX_TOKEN && child_kind != LITRYN_SYNTAX_TRIVIA &&
                        child_kind != LITRYN_SYNTAX_COMMENT)
                    {
                        diagnose(p, args, LITRYN_SYNTAX_DIAG_UNEXPECTED, node(p, args)->info.start,
                                 node(p, args)->info.length);
                        break;
                    }
                }
            }
            open_end = p->cursor;
        }
        if (litryn_parser_peek(&open_end, 0) == '[' && literal_ahead(p, open_end))
        {
            trivia(p, id, false);
            attach(p, id, parse_literal(p, true, false));
            p->binding = previous_binding;
            p->construct_indent = previous_indent;
            --p->depth;
            return finish(p, id);
        }
        if (!braced_body_ahead(p, open_end))
        {
            missing(p, id, LITRYN_SYNTAX_EXPECT_BYTE, '{');
            missing(p, id, LITRYN_SYNTAX_EXPECT_CONTENT, 0);
            p->construct_indent = previous_indent;
            --p->depth;
            return finish(p, id);
        }
        trivia(p, id, false);
        leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
        open_end = p->cursor;
    }
    open_frame(p, '}');
    p->binding.active = false;
    const bool outer_code = p->cursor.code;
    const bool outer_row = p->cursor.row;
    p->cursor.code = false; /* Formatting bodies are text. */
    p->cursor.row = false;
    /* Its body is inline text: unclosed, it ends before a blank line. */
    const bool outer_inline = p->inline_text;
    p->inline_text = true;
    const size_t outer_checkpoint = p->checkpoint_start;
    while (p->result == LITRYN_OK && peek(p) >= 0 && peek(p) != '}' && !paragraph_end_at(p))
    {
        /* Most marks hold a word or two: the first child has no restart point, nor has what stands
         * on lines of its own. */
        if (!keep_children(p, id, false, open_end.position, flow))
        {
            content_child(p, id, false, open_end.position, flow, p->goes_on);
        }
    }
    p->checkpoint_start = outer_checkpoint;
    p->inline_text = outer_inline;
    close_frame(p, id);
    p->cursor.code = outer_code;
    p->cursor.row = outer_row;
    p->binding = previous_binding;
    p->construct_indent = previous_indent;
    --p->depth;
    return finish(p, id);
}

/* Whether the cursor stands between the parts of a body that holds no text, where white space is
 * trivia as a comment is. (The root's stays: what is written beside a declaration there is a
 * paragraph, which its reader locates.) */
static bool between_parts(const parser *p, bool root)
{
    return p->cursor.code && !root;
}

/* Whether the byte at the cursor is text of its line and begins nothing else there. */
static bool text_ahead(const parser *p)
{
    const litryn_parser_cursor *at = &p->cursor;
    const int byte = litryn_parser_peek(at, 0);
    return byte >= 0 && litryn_parser_newline(at) == 0 && byte != '\\' && byte != '{' &&
           byte != '}' && !(at->row && byte == '|') &&
           !((byte == '^' || byte == '_') && litryn_parser_peek(at, 1) == '{') &&
           !litryn_parser_comment_opens(*at);
}

/* Whether a command, maths, or the `^{` or `_{` of a script begins at the cursor. */
static bool inline_construct_at(const parser *p)
{
    const int byte = peek(p);
    const int next = litryn_parser_peek(&p->cursor, 1);
    return byte == '\\' ? letter(next) || next == '(' : (byte == '^' || byte == '_') && next == '{';
}

/* The one at the cursor, as a child of `owner`: of a body whose paragraphs have no node
 * (`compact`), whose own child begins with it, or of a paragraph's node, which an edit may read
 * again from here on, however long it is: it is read whatever was wrong before it, and taken over
 * with those behind it where they stand as they stood. */
static void parse_inline_construct(parser *p, size_t owner, bool root, bool compact)
{
    if (!compact && keep_children(p, owner, root, SIZE_MAX, CONTENT_FLOW_INLINE))
    {
        return;
    }
    size_t point = LITRYN_SYNTAX_NONE;
    if (!compact)
    {
        point = restart_point(p, root, SIZE_MAX, CONTENT_FLOW_INLINE);
        p->panic = false;
    }
    size_t child;
    if (peek(p) != '\\')
    {
        /* A fixed wrapper as \\strong is: its `^{` or `_{` header, its text, its `}`. */
        litryn_parser_cursor marker_end = p->cursor;
        litryn_parser_advance(&marker_end, 1);
        child = parse_formatting(
            p, peek(p) == '^' ? LITRYN_SYNTAX_SUPERSCRIPT : LITRYN_SYNTAX_SUBSCRIPT, marker_end,
            CONTENT_FLOW_PRESENTATION);
    }
    else
    {
        child =
            litryn_parser_peek(&p->cursor, 1) == '(' ? parse_inline_math(p) : parse_construct(p);
    }
    if (p->result == LITRYN_OK)
    {
        node(p, child)->checkpoint = point;
        attach(p, owner, child);
    }
}

/* The rest of a line, or up to a block's command, as children of `owner`: a paragraph's node, or
 * for a paragraph without one (`compact`) its body, whose child ends before the next command. */
static void parse_inline_line(parser *p, size_t owner, bool root, bool compact)
{
    while (p->result == LITRYN_OK && peek(p) >= 0 && litryn_parser_newline(&p->cursor) == 0)
    {
        const bool block_child = block_command_prefix(p->cursor) == 0;
        if (block_child || (p->cursor.row && peek(p) == '|'))
        {
            break; /* A row's `|` ends its cell's paragraph (LANGUAGE §8). */
        }
        if (root && p->cursor.position != p->child_start && declares_at(p))
        {
            break; /* What stands before a declaration is no part of it. */
        }
        if (between_parts(p, root) && horizontal(peek(p)))
        {
            trivia(p, owner, true);
        }
        else if (litryn_parser_comment_opens(p->cursor))
        {
            litryn_parser_cursor end = p->cursor;
            litryn_parser_comment(&end);
            p->cursor.length = end.length;
            leaf(p, owner, LITRYN_SYNTAX_COMMENT, end.position - p->cursor.position);
        }
        else if (inline_construct_at(p))
        {
            if (compact && p->cursor.position != p->child_start)
            {
                p->goes_on = true;
                break;
            }
            parse_inline_construct(p, owner, root, compact);
        }
        else if (peek(p) == '\\')
        {
            attach(p, owner, parse_prose_escape(p));
        }
        else if (peek(p) == '}')
        {
            if (!root)
            {
                break;
            }
            unexpected(p, owner, 1);
        }
        else if (peek(p) == '{')
        {
            /* In text, a `{` no command body, prose script, maths or literal body took opens no
             * group of its own (LANGUAGE §2): the group is kept and parsed for recovery, and
             * located. In code (the root and bodies of parts), which admits no text, the reader of
             * that code locates it. */
            const bool text = !p->cursor.code;
            const size_t group_start = p->cursor.position;
            const size_t group = parse_content(p, false);
            if (text)
            {
                diagnose(p, group, LITRYN_SYNTAX_DIAG_BARE_GROUP, group_start,
                         p->cursor.position - group_start);
            }
            attach(p, owner, group);
        }
        else
        {
            const size_t text = begin(p, LITRYN_SYNTAX_RAW_CONTENT, p->cursor.position);
            do
            {
                litryn_parser_advance(&p->cursor, 1);
                litryn_parser_text(&p->cursor);
            } while (text_ahead(p));
            attach(p, owner, finish(p, text));
        }
    }
}

/* A `|` directly in a \\row's body: the separator ending one cell (LANGUAGE §8). */
static size_t parse_cell_separator(parser *p)
{
    const size_t id = begin(p, LITRYN_SYNTAX_CELL_SEPARATOR, p->cursor.position);
    leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
    return finish(p, id);
}

static size_t parse_blank_line(parser *p)
{
    const line_head line = inspect_line(p, p->cursor);
    const size_t id = begin(p, LITRYN_SYNTAX_BLANK_LINE, p->cursor.position);
    if (line.first_non_h != p->cursor.position)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, line.first_non_h - p->cursor.position);
    }
    if (line.newline_length != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, line.newline_length);
    }
    return finish(p, id);
}

/* A comment-only logical line is trivia, not a Paragraph or a blank-line
 * barrier. Scan opaque interiors once and leave outside newlines explicit. */
static bool comment_line(litryn_parser_cursor *cursor)
{
    litryn_parser_cursor end = *cursor;
    bool comment = false;
    for (;;)
    {
        scan_horizontal(&end);
        if (litryn_parser_comment_opens(end))
        {
            comment = true;
            litryn_parser_comment(&end);
        }
        else
        {
            break;
        }
    }
    if (!comment || (litryn_parser_peek(&end, 0) >= 0 && litryn_parser_newline(&end) == 0))
    {
        return false;
    }
    litryn_parser_advance(&end, litryn_parser_newline(&end));
    *cursor = end;
    return true;
}

static void comment_lines(parser *p, size_t parent, size_t end, bool soft)
{
    while (p->result == LITRYN_OK && p->cursor.position < end)
    {
        if (soft && litryn_parser_newline(&p->cursor) != 0)
        {
            leaf(p, parent, LITRYN_SYNTAX_SOFT_NEWLINE, litryn_parser_newline(&p->cursor));
            continue;
        }
        litryn_parser_cursor next = p->cursor;
        bool comment;
        const size_t length = trivia_part(&next, false, false, &comment);
        assert(length != 0);
        p->cursor.length = next.length;
        leaf(p, parent, comment ? LITRYN_SYNTAX_COMMENT : LITRYN_SYNTAX_TRIVIA, length);
    }
}

static void skip_comment_lines(litryn_parser_cursor *cursor)
{
    while (comment_line(cursor))
    {
    }
}

static bool try_standalone(parser *p, size_t *out)
{
    const line_head initial = inspect_line(p, p->cursor);
    const size_t id = begin(p, LITRYN_SYNTAX_STANDALONE_CONSTRUCT, p->cursor.position);
    if (initial.first_non_h != p->cursor.position)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, initial.first_non_h - p->cursor.position);
    }
    if (peek(p) != '\\' || !letter(litryn_parser_peek(&p->cursor, 1)))
    {
        return false;
    }
    const bool declares = declares_at(p);
    attach(p, id, parse_construct(p));
    /* Classification and publication use the same owned trivia scan. Only
     * comment interiors may cross a physical newline; visible suffixes keep
     * the command inline, but for a declaration, which they are no part of. */
    trivia(p, id, true);
    const size_t newline = litryn_parser_newline(&p->cursor);
    if (peek(p) >= 0 && newline == 0 && !declares)
    {
        return false;
    }
    if (newline != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, newline);
    }
    *out = finish(p, id);
    return p->result == LITRYN_OK;
}

/* Whether the line at the cursor could hold a standalone construct: a block command after its
 * indentation, not one whose flow is inline or presentation. */
static bool standalone_candidate(const parser *p)
{
    const line_head line = inspect_line(p, p->cursor);
    if (line.blank)
    {
        return false;
    }
    litryn_parser_cursor scan = p->cursor;
    litryn_parser_advance(&scan, line.first_non_h - line.start);
    if (litryn_parser_peek(&scan, 0) != '\\' || !letter(litryn_parser_peek(&scan, 1)))
    {
        return false;
    }
    const command_flow flow = command_flow_at(scan);
    return flow != COMMAND_FLOW_INLINE && flow != COMMAND_FLOW_PRESENTATION;
}

/* A standalone construct (standalone_candidate) parsed once at the cursor into *out, kept when it
 * is one (nothing but trivia after it on its line, or a declaration); otherwise every node,
 * diagnostic and checkpoint it made and the parser's state are restored, a failed allocation kept,
 * and it returns false. Parsing once, never a trial and then again, keeps a nested construct's cost
 * linear in its depth.
 */
static bool standalone_parse(parser *p, size_t *out)
{
    const parser saved = *p;
    const size_t nodes = p->tree->nodes.length;
    const size_t diagnostics = p->tree->diagnostics.length;
    const size_t checkpoints = p->tree->checkpoints.length;
    size_t id = LITRYN_SYNTAX_NONE;
    if (try_standalone(p, &id) && p->result == LITRYN_OK)
    {
        *out = id;
        return true;
    }
    const litryn_result trial_result = p->result;
    p->tree->nodes.length = nodes;
    p->tree->diagnostics.length = diagnostics;
    p->tree->checkpoints.length = checkpoints;
    *p = saved;
    if (trial_result != LITRYN_OK)
    {
        p->result = trial_result;
    }
    return false;
}

/* What a look ahead's verdict may depend on besides its position, depth and open frames. */
static litryn_syntax_lookahead lookahead_key(const parser *p)
{
    return (litryn_syntax_lookahead){
        .position = p->cursor.position,
        .depth = p->depth,
        .frames = p->frame_count,
        .state = (unsigned char)((unsigned)p->cursor.code | (unsigned)p->cursor.row << 1 |
                                 (unsigned)p->panic << 2 | (unsigned)p->body_code << 3 |
                                 (unsigned)p->body_row << 4 | (unsigned)p->value_call << 5 |
                                 (unsigned)p->binding.active << 6 |
                                 (unsigned)p->cursor.line_prefix << 7),
    };
}

/* The slot holding `key`'s verdict, or the free slot it would take. */
static litryn_syntax_lookahead *lookahead_slot(const litryn_vector *table,
                                               const litryn_syntax_lookahead *key)
{
    litryn_syntax_lookahead *slots = table->data;
    const size_t mask = table->length - 1;
    size_t at = (size_t)(((litryn_u64)key->position * UINT64_C(0x9e3779b97f4a7c15)) >> 17) & mask;
    for (;; at = (at + 1) & mask)
    {
        const litryn_syntax_lookahead *slot = &slots[at];
        if (slot->verdict == 0 || (slot->position == key->position && slot->depth == key->depth &&
                                   slot->frames == key->frames && slot->state == key->state))
        {
            return &slots[at];
        }
    }
}

/* Records a verdict, the table doubled (from 64 slots) before it is half full. */
static void lookahead_remember(parser *p, litryn_syntax_lookahead key, bool standalone)
{
    litryn_syntax_builder *b = p->tree;
    if (p->result != LITRYN_OK)
    {
        return;
    }
    if (b->lookahead_count + 1 > b->lookahead.length / 2)
    {
        const size_t capacity = b->lookahead.length ? b->lookahead.length * 2 : 64;
        litryn_vector grown;
        p->result = litryn_vector_init(&grown, b->allocator, sizeof(litryn_syntax_lookahead),
                                       _Alignof(litryn_syntax_lookahead));
        if (p->result == LITRYN_OK && capacity <= SIZE_MAX / 4 / sizeof(litryn_syntax_lookahead))
        {
            p->result = litryn_vector_reserve(&grown, capacity);
        }
        else if (p->result == LITRYN_OK)
        {
            p->result = LITRYN_ERROR_OUT_OF_MEMORY;
        }
        if (p->result != LITRYN_OK)
        {
            litryn_vector_destroy(&grown);
            return;
        }
        memset(grown.data, 0, capacity * sizeof(litryn_syntax_lookahead));
        grown.length = capacity;
        const litryn_syntax_lookahead *old = b->lookahead.data;
        for (size_t i = 0; i < b->lookahead.length; ++i)
        {
            if (old[i].verdict != 0)
            {
                *lookahead_slot(&grown, &old[i]) = old[i];
            }
        }
        litryn_vector_destroy(&b->lookahead);
        b->lookahead = grown;
    }
    litryn_syntax_lookahead *slot = lookahead_slot(&b->lookahead, &key);
    b->lookahead_count += slot->verdict == 0;
    key.verdict = standalone ? 2 : 1;
    *slot = key;
}

/* The verdict remembered for `key`, 0 for none. */
static unsigned char lookahead_known(const parser *p, const litryn_syntax_lookahead *key)
{
    return p->result == LITRYN_OK && !p->unremembered && p->tree->lookahead.length != 0
               ? lookahead_slot(&p->tree->lookahead, key)->verdict
               : 0;
}

/* The construct that begins the line at the cursor, where it stands alone there
 * (standalone_parse). That one does not is remembered, as a look ahead's verdict is: it is read
 * again in its paragraph, and so is each one in it, which would be tried again there. */
static bool standalone_here(parser *p, size_t *out)
{
    if (!standalone_candidate(p))
    {
        return false;
    }
    const litryn_syntax_lookahead key = lookahead_key(p);
    if (lookahead_known(p, &key) == 1)
    {
        return false;
    }
    if (standalone_parse(p, out))
    {
        return true;
    }
    if (!p->unremembered)
    {
        lookahead_remember(p, key, false);
    }
    return false;
}

/* Whether a standalone construct begins at the cursor (a paragraph's next line), parsed on a
 * copy and rolled back. Its verdict is remembered for this position and parser state (kept
 * across roll backs: a function of them), so the paragraphs of constructs nested in constructs,
 * each looking ahead at the next, look at each one once: nested d deep, about d^2 / 2 parses of
 * a level, never 2^d. */
static bool standalone_ahead(parser *p)
{
    if (!standalone_candidate(p))
    {
        return false;
    }
    const litryn_syntax_lookahead key = lookahead_key(p);
    const unsigned char known = lookahead_known(p, &key);
    if (known != 0)
    {
        return known == 2;
    }
    const parser saved = *p;
    const size_t nodes = p->tree->nodes.length;
    const size_t diagnostics = p->tree->diagnostics.length;
    const size_t checkpoints = p->tree->checkpoints.length;
    size_t ignored = LITRYN_SYNTAX_NONE;
    const bool standalone = standalone_parse(p, &ignored);
    const litryn_result trial_result = p->result;
    p->tree->nodes.length = nodes;
    p->tree->diagnostics.length = diagnostics;
    p->tree->checkpoints.length = checkpoints;
    *p = saved;
    if (trial_result != LITRYN_OK)
    {
        p->result = trial_result;
        return false;
    }
    if (!p->unremembered)
    {
        lookahead_remember(p, key, standalone);
    }
    return standalone && p->result == LITRYN_OK;
}

static size_t parse_flow_block(parser *p, size_t prefix)
{
    const size_t start = p->cursor.position;
    const size_t id = begin(p, LITRYN_SYNTAX_STANDALONE_CONSTRUCT, start);
    if (prefix != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, prefix);
    }
    attach(p, id, parse_construct(p));
    {
        litryn_parser_cursor tail = p->cursor;
        scan_horizontal(&tail);
        if (tail.position != p->cursor.position)
        {
            leaf(p, id, LITRYN_SYNTAX_TRIVIA, tail.position - p->cursor.position);
        }
        const size_t newline = litryn_parser_newline(&p->cursor);
        if (newline != 0)
        {
            leaf(p, id, LITRYN_SYNTAX_TRIVIA, newline);
        }
    }
    return finish(p, id);
}

/* A paragraph: with a node of its own, or for `owner`, a body whose paragraphs have none, those of
 * its records that belong to one child of that (content_child). */
static size_t parse_paragraph(parser *p, bool root, size_t owner)
{
    const bool compact = owner != LITRYN_SYNTAX_NONE;
    const size_t id = compact ? owner : begin(p, LITRYN_SYNTAX_PARAGRAPH, p->cursor.position);
    do
    {
        parse_inline_line(p, id, root, compact);
        if (litryn_parser_newline(&p->cursor) == 0 ||
            (compact && p->inline_text && paragraph_end_at(p)))
        {
            break; /* An unclosed inline body ends before its paragraph's blank line. */
        }
        {
            litryn_parser_cursor next = p->cursor;
            const size_t newline = litryn_parser_newline(&next);
            litryn_parser_advance(&next, newline);
            const size_t comment_start = next.position;
            skip_comment_lines(&next);
            /* The next line is looked at from the parser itself, its cursor moved there and back:
             * a copy of the whole parser here would sit in every nesting level's frame. The
             * lookahead restores everything else it changes, and the comment lines' dependency
             * is recorded after it, as it was not yet when the line was looked at. */
            const litryn_parser_cursor here = p->cursor;
            p->cursor = next;
            const bool ends = (!root && litryn_parser_peek(&next, 0) == '}') ||
                              inspect_block(p) != CONTENT_BLOCK_PARAGRAPH ||
                              block_command_prefix(next) != SIZE_MAX || standalone_ahead(p);
            p->cursor = here;
            if (next.position != comment_start)
            {
                lookahead_dependency(p, next.position);
            }
            if (ends)
            {
                if (p->result != LITRYN_OK)
                {
                    break;
                }
                leaf(p, id, compact ? LITRYN_SYNTAX_SOFT_NEWLINE : LITRYN_SYNTAX_TRIVIA, newline);
                break;
            }
            if (p->result != LITRYN_OK)
            {
                break;
            }
            const bool soft = !between_parts(p, root);
            leaf(p, id, soft ? LITRYN_SYNTAX_SOFT_NEWLINE : LITRYN_SYNTAX_TRIVIA, newline);
            comment_lines(p, id, next.position, soft);
        }
    } while (p->result == LITRYN_OK && peek(p) >= 0 && (root || peek(p) != '}'));
    return compact ? id : finish(p, id);
}

/* The line's indentation as what follows the cursor on it is read by it: 0 where that is nothing,
 * or only what closes the bodies open there. */
static size_t indentation_ahead(const parser *p)
{
    litryn_parser_cursor next = p->cursor;
    while (litryn_parser_peek(&next, 0) == '}')
    {
        litryn_parser_advance(&next, 1);
    }
    return litryn_parser_peek(&next, 0) < 0 || litryn_parser_newline(&next) != 0
               ? 0
               : p->cursor.indentation;
}

static litryn_syntax_checkpoint checkpoint(const parser *p, bool root, size_t content_start,
                                           content_flow flow)
{
    litryn_syntax_checkpoint c = {0};
    if (p->cursor.position <= p->lookahead_end && p->lookahead_start < p->cursor.position)
    {
        c.lookahead_dependency = p->cursor.position - p->lookahead_start;
        c.lookahead_reach = p->lookahead_end - p->cursor.position;
    }
    c.line_start = p->cursor.position == p->cursor.line_start;
    c.indentation = indentation_ahead(p);
    c.construct_indent = p->construct_indent;
    c.depth = (unsigned char)p->depth;
    c.frame_count = (unsigned char)p->frame_count;
    c.previous = p->cursor.previous;
    c.line_prefix = p->cursor.line_prefix;
    c.code = p->cursor.code;
    c.row = p->cursor.row;
    c.content_start = p->cursor.position == content_start;
    c.root = root;
    c.inline_text = p->inline_text;
    c.flow = (unsigned char)(p->goes_on ? CONTENT_FLOW_GOES_ON : flow);
    c.goes_on = p->goes_on || flow == CONTENT_FLOW_INLINE;
    for (size_t i = 0; i < p->frame_count; ++i)
    {
        const litryn_u64 code = p->closers[i] == ')' ? 0u : p->closers[i] == ']' ? 1u : 2u;
        c.closers[i / 32] |= code << ((i % 32) * 2);
    }
    return c;
}

/* The body closes at the cursor: what follows on that line is read by its indentation. */
static void closes_here(parser *p, size_t body)
{
    if (p->result == LITRYN_OK)
    {
        const size_t indentation = indentation_ahead(p);
        node(p, body)->closing_indent =
            indentation < UINT32_MAX ? (litryn_u32)indentation : UINT32_MAX;
        node(p, body)->closing_wrong = p->panic;
    }
}

/* Restart point `c` for what begins at the cursor, by its place among them: lookahead from here on
 * is that node's. */
static size_t add_restart_point(parser *p, litryn_syntax_checkpoint c)
{
    const size_t at = p->tree->checkpoints.length;
    append(p, &p->tree->checkpoints, &c);
    p->checkpoint_start = p->cursor.position;
    return at;
}

static size_t restart_point(parser *p, bool root, size_t content_start, content_flow flow)
{
    return add_restart_point(p, checkpoint(p, root, content_start, flow));
}

/* One content child of `parent`, with a restart point on its first record when `pointed`, which
 * what follows is read from until the next has one: a paragraph, a blank line, a construct on lines
 * of its own. Of a paragraph without a node of its own a child ends before the next command, maths
 * or script then, which begins the next one. */
static void content_child(parser *p, size_t parent, bool root, size_t start, content_flow flow,
                          bool pointed)
{
    const bool compact = flow == CONTENT_FLOW_PRESENTATION;
    const size_t owner = compact ? parent : LITRYN_SYNTAX_NONE;
    const size_t before = p->result == LITRYN_OK ? node(p, parent)->last_child : LITRYN_SYNTAX_NONE;
    const size_t previous_child = p->child_start;
    p->child_start = p->cursor.position;
    const size_t point = pointed ? restart_point(p, root, start, flow) : LITRYN_SYNTAX_NONE;
    size_t child = LITRYN_SYNTAX_NONE;
    const bool goes_on = p->goes_on;
    p->goes_on = false;
    p->panic = false;
    const size_t flow_prefix = block_command_prefix(p->cursor);
    litryn_parser_cursor comment_end = p->cursor;
    if (goes_on)
    {
        child = parse_paragraph(p, root, owner);
    }
    else if (comment_line(&comment_end))
    {
        child = compact ? parent : begin(p, LITRYN_SYNTAX_TRIVIA, p->cursor.position);
        comment_lines(p, child, comment_end.position, compact);
        if (!compact)
        {
            finish(p, child);
        }
    }
    else if (p->cursor.row && peek(p) == '|')
    {
        child = parse_cell_separator(p);
    }
    else if (flow_prefix != SIZE_MAX)
    {
        child = parse_flow_block(p, flow_prefix);
    }
    else if (root || p->cursor.position == p->cursor.line_start)
    {
        const content_block_kind kind = inspect_block(p);
        switch (kind)
        {
            case CONTENT_BLOCK_BLANK:
                child = parse_blank_line(p);
                break;
            case CONTENT_BLOCK_PARAGRAPH:
            default:
                if (!standalone_here(p, &child))
                {
                    child = parse_paragraph(p, root, owner);
                }
                break;
        }
    }
    else if (p->cursor.row && inspect_line(p, p->cursor).blank)
    {
        /* The rest of a row's line after its opening brace or a `|`: trivia, never a blank line
         * between paragraphs (LANGUAGE §8). */
        const line_head line = inspect_line(p, p->cursor);
        child = begin(p, LITRYN_SYNTAX_TRIVIA, p->cursor.position);
        if (line.first_non_h != p->cursor.position)
        {
            leaf(p, child, LITRYN_SYNTAX_TRIVIA, line.first_non_h - p->cursor.position);
        }
        if (line.newline_length != 0)
        {
            leaf(p, child, LITRYN_SYNTAX_TRIVIA, line.newline_length);
        }
        finish(p, child);
    }
    else
    {
        child = !compact && inspect_line(p, p->cursor).blank ? parse_blank_line(p)
                                                             : parse_paragraph(p, root, owner);
    }
    if (p->result == LITRYN_OK)
    {
        if (child != parent)
        {
            attach(p, parent, child);
        }
        if (pointed)
        {
            const size_t first = before == LITRYN_SYNTAX_NONE ? node(p, parent)->first_child
                                                              : node(p, before)->next_sibling;
            node(p, first)->checkpoint = point;
        }
    }
    p->child_start = previous_child;
}

static size_t parse_content_flow(parser *p, bool root, content_flow flow)
{
    size_t id;
    size_t start;
    const binding_context previous = p->binding;
    if (!enter(p, &id))
    {
        return id;
    }
    p->binding.active = false;
    p->panic = false;
    const bool outer_code = p->cursor.code;
    const bool outer_row = p->cursor.row;
    p->cursor.code = root || p->body_code;
    p->cursor.row = !root && p->body_row;
    const bool inline_text = !root && p->body_inline;
    const bool outer_inline = p->inline_text;
    const text_value outer_text = p->text;
    p->text = TEXT_VALUE_NONE;
    p->inline_text = inline_text;
    p->body_code = false;
    p->body_row = false;
    p->body_inline = false;
    id = begin(p, root ? LITRYN_SYNTAX_SOURCE : LITRYN_SYNTAX_CONTENT, p->cursor.position);
    if (!root)
    {
        leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
        open_frame(p, '}');
    }
    else if (litryn_parser_matches(p->cursor, "\xef\xbb\xbf"))
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, 3);
        p->cursor.line_start = p->cursor.position;
        p->cursor.line_prefix = true;
    }
    start = p->cursor.position;
    const size_t outer_checkpoint = p->checkpoint_start;
    while (peek(p) >= 0 && (root || peek(p) != '}') && !(inline_text && paragraph_end_at(p)))
    {
        if (!keep_children(p, id, root, start, flow))
        {
            content_child(p, id, root, start, flow, true);
        }
    }
    p->checkpoint_start = outer_checkpoint;
    p->inline_text = outer_inline;
    p->text = outer_text;
    if (!root)
    {
        closes_here(p, id);
        close_frame(p, id);
    }
    p->cursor.code = outer_code;
    p->cursor.row = outer_row;
    p->binding = previous;
    --p->depth;
    return finish(p, id);
}

static size_t parse_content(parser *p, bool root)
{
    return parse_content_flow(p, root, root ? CONTENT_FLOW_BLOCK : CONTENT_FLOW_CONTEXTUAL);
}

static litryn_result validate_input(const litryn_source *source, const litryn_token_stream *tokens,
                                    litryn_u64 revision)
{
    if (source == NULL || tokens == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision == 0 || litryn_source_revision(source) != revision ||
        tokens->source_revision != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (litryn_source_length(source) != tokens->source_length ||
        tokens->tokens.total[0] != tokens->source_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Tokens are opaque and built only by the validated lexer. Block width sums
     * prove length association without scanning every unchanged token again. */
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_parse(litryn_syntax_tree *tree, const litryn_source *source,
                                       const litryn_token_stream *tokens,
                                       litryn_u64 expected_revision)
{
    litryn_syntax_tree staged;
    litryn_syntax_builder builder;
    parser p = {0};
    litryn_blocks_work previous_records = {0};
    litryn_blocks_work previous_ledger = {0};
    litryn_result result;
    bool published = false;
    if (tree == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (tree->publication == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    result = validate_input(source, tokens, expected_revision);
    if (result != LITRYN_OK)
    {
        return result;
    }
    result = litryn_syntax_storage_init(&staged, tree->allocator);
    if (result != LITRYN_OK)
    {
        litryn_syntax_storage_destroy(&staged);
        return result;
    }
    result = litryn_syntax_builder_init(&builder, tree->allocator);
    staged.source_revision = expected_revision;
    staged.source_length = litryn_source_length(source);
    p.tree = &builder;
    p.unremembered = tree->test_disable_lookahead_memo;
    staged.test_disable_lookahead_memo = tree->test_disable_lookahead_memo;
    p.result = result;
    if (p.result == LITRYN_OK)
    {
        p.result = litryn_parser_cursor_init(source, expected_revision, &p.cursor);
    }
    if (p.result == LITRYN_OK)
    {
        builder.root = parse_content(&p, true);
        assert(p.result != LITRYN_OK || p.cursor.position == staged.source_length);
    }
    result = p.result;
    if (result == LITRYN_OK)
    {
        result = litryn_syntax_freeze(&staged.records, &builder, builder.root, 0);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_tokens_ledger(&staged.ledger, NULL, 0, tokens, NULL);
    }
    if (result == LITRYN_OK)
    {
        const litryn_syntax_tree previous = *tree;
        previous_records = previous.records.work;
        previous_ledger = previous.ledger.work;
        staged.publication = tree->publication + 1;
        staged.token_publication = tokens->publication;
        staged.root = 0;
        staged.test_line_bytes = builder.line_bytes;
        staged.stats = (litryn_incremental_stats){.bytes = staged.source_length,
                                                  .records = staged.records.total[1]};
        staged.stats.primary_publication = staged.records.work;
        staged.stats.secondary_publication = staged.ledger.work;
        *tree = staged;
        staged = previous;
        published = true;
    }
    litryn_syntax_builder_destroy(&builder);
    litryn_syntax_storage_destroy(&staged);
    if (published)
    {
        tree->stats.primary_cleanup =
            litryn_blocks_work_delta(staged.records.work, previous_records);
        tree->stats.secondary_cleanup =
            litryn_blocks_work_delta(staged.ledger.work, previous_ledger);
    }
    return result;
}

static bool checkpoint_equal(litryn_syntax_checkpoint a, litryn_syntax_checkpoint b)
{
    return a.line_start == b.line_start && a.indentation == b.indentation &&
           a.construct_indent == b.construct_indent && a.closers[0] == b.closers[0] &&
           a.closers[1] == b.closers[1] && a.depth == b.depth && a.frame_count == b.frame_count &&
           a.previous == b.previous && a.line_prefix == b.line_prefix &&
           a.content_start == b.content_start && a.root == b.root && a.flow == b.flow &&
           a.inline_text == b.inline_text && a.code == b.code && a.row == b.row &&
           a.lookahead_reach == b.lookahead_reach &&
           a.lookahead_dependency == b.lookahead_dependency;
}

/* The parser at byte `position`, its line and the lookahead there as restart point `c` has them. */
static void restore_cursor(parser *p, size_t position, litryn_syntax_checkpoint c)
{
    p->result = litryn_parser_cursor_seek(&p->cursor, position);
    if (p->result != LITRYN_OK)
    {
        return;
    }
    /* Preserve an unchanged preceding owner's attachment/placement dependency
     * on the first rebuilt child, and on what of it the owner looked at: its own
     * lookahead replaces this state, but no checkpoint may lose the incoming proof. */
    p->lookahead_start = position - c.lookahead_dependency;
    p->lookahead_end = position + c.lookahead_reach;
    /* Of a line begun before, only that it was is read. */
    p->cursor.line_start = position - (c.line_start ? 0u : 1u);
    p->cursor.indentation = c.indentation;
    p->cursor.line_prefix = c.line_prefix;
    p->cursor.previous = c.previous;
}

static void restore_checkpoint(parser *p, size_t position, litryn_syntax_checkpoint c)
{
    restore_cursor(p, position, c);
    p->cursor.code = c.code;
    p->cursor.row = c.row;
    p->inline_text = c.inline_text;
    p->goes_on = c.flow == CONTENT_FLOW_GOES_ON;
    p->depth = c.depth;
    p->frame_count = c.frame_count;
    p->construct_indent = c.construct_indent;
    for (size_t i = 0; i < p->frame_count; ++i)
    {
        const litryn_u64 code = (c.closers[i / 32] >> ((i % 32) * 2)) & 3u;
        p->closers[i] = (unsigned char)(code == 0 ? ')' : code == 1 ? ']' : '}');
    }
}

static bool resize_count(size_t original, size_t removed, size_t added, size_t *out)
{
    if (removed > original || added > SIZE_MAX - (original - removed))
    {
        return false;
    }
    *out = original - removed + added;
    return true;
}

/* Children of one body read again, [new_start, new_end) of the new source, in place of its entries
 * [first, end), the last source's bytes [old_start, old_end). */
typedef struct incremental_island
{
    litryn_syntax_tree forest;
    size_t first, end;
    size_t old_start, old_end, new_start, new_end;
    size_t removed_children, added_children;
    size_t change_first, change_count;
    /* What the restart point after it now depends on, where that alone changes there; else 0. */
    size_t incoming_distance;
    litryn_vector runs; /* litryn_syntax_run, in its forest. */
} incremental_island;

static bool parser_add_size(size_t left, size_t right, size_t *out)
{
    return left <= SIZE_MAX - right && ((*out = left + right), true);
}

/* What islands replace and add below their body. */
typedef struct island_sums
{
    size_t removed_bytes, added_bytes;
    size_t removed_entries, added_entries;
    size_t removed_nodes, added_nodes;
    size_t removed_children, added_children;
    size_t kept_bytes, kept_nodes; /* Of the added ones, those of runs. */
} island_sums;

static litryn_result sum_islands(const litryn_syntax_tree *tree, const incremental_island *islands,
                                 size_t count, island_sums *out)
{
    *out = (island_sums){0};
    for (size_t i = 0; i < count; ++i)
    {
        const incremental_island *island = &islands[i];
        size_t before[LITRYN_BLOCK_METRICS];
        size_t after[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix(&tree->records, island->first, before);
        litryn_blocks_prefix(&tree->records, island->end, after);
        if (!parser_add_size(out->removed_bytes, island->old_end - island->old_start,
                             &out->removed_bytes) ||
            !parser_add_size(out->added_bytes, island->new_end - island->new_start,
                             &out->added_bytes) ||
            !parser_add_size(out->removed_entries, island->end - island->first,
                             &out->removed_entries) ||
            !parser_add_size(out->added_entries, island->forest.records.count - 1,
                             &out->added_entries) ||
            !parser_add_size(out->removed_nodes, after[1] - before[1], &out->removed_nodes) ||
            !parser_add_size(out->added_nodes, island->forest.records.total[1] - 1,
                             &out->added_nodes) ||
            !parser_add_size(out->removed_children, island->removed_children,
                             &out->removed_children) ||
            !parser_add_size(out->added_children, island->added_children, &out->added_children))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        for (size_t k = 0; k < island->runs.length; ++k)
        {
            const litryn_syntax_run *run = (const litryn_syntax_run *)island->runs.data + k;
            out->kept_bytes += run->length;
            out->kept_nodes += run->nodes;
        }
    }
    return LITRYN_OK;
}

/* A place of the last source in the new one, for a diagnostic of a node round the islands. False
 * inside an island: where the diagnostic ends cannot be told from what replaced it. */
static bool map_past_islands(const incremental_island *islands, size_t count, size_t position,
                             size_t *out)
{
    *out = position;
    for (size_t i = 0; i < count && position > islands[i].old_start; ++i)
    {
        if (position < islands[i].old_end)
        {
            return false;
        }
        *out = islands[i].new_end + (position - islands[i].old_end);
    }
    return true;
}

/* A node that holds the islands, with its own diagnostics: `body` itself, or one round it. */
static litryn_result publish_ancestor(litryn_blocks *out, const litryn_syntax_tree *tree,
                                      size_t entry, size_t body, const incremental_island *islands,
                                      size_t count, const island_sums *sums, bool *unsupported)
{
    const size_t start = litryn_parser_entry_start(tree, entry);
    litryn_syntax_record record = *litryn_syntax_record_at(tree, entry);
    const size_t metadata = record.as.node.metadata;
    if (!resize_count(record.as.node.length, sums->removed_bytes, sums->added_bytes,
                      &record.as.node.length) ||
        !resize_count(record.as.node.entries, sums->removed_entries, sums->added_entries,
                      &record.as.node.entries) ||
        !resize_count(record.as.node.nodes, sums->removed_nodes, sums->added_nodes,
                      &record.as.node.nodes) ||
        (entry == body && !resize_count(record.as.node.children, sums->removed_children,
                                        sums->added_children, &record.as.node.children)))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_result result = litryn_blocks_append(out, &record);
    for (size_t i = 1; result == LITRYN_OK && i <= metadata; ++i)
    {
        record = *litryn_syntax_record_at(tree, entry + i);
        if (record.type == LITRYN_SYNTAX_RECORD_DIAGNOSTIC)
        {
            size_t from;
            size_t to;
            if (!map_past_islands(islands, count, start + record.as.diagnostic.offset, &from) ||
                !map_past_islands(islands, count,
                                  start + record.as.diagnostic.offset + record.as.diagnostic.length,
                                  &to))
            {
                *unsupported = true;
                return LITRYN_ERROR_LIMIT;
            }
            record.as.diagnostic.offset = from - start;
            record.as.diagnostic.length = to - from;
        }
        result = litryn_blocks_append(out, &record);
    }
    return result;
}

/* The last tree with each island in place of what it replaces, below one body. Only the nodes
 * round them are copied; every range between is shared. *unsupported where one of those has a
 * diagnostic that ends inside what was read again. */
static litryn_result publish_islands(litryn_syntax_tree *tree, const litryn_token_stream *tokens,
                                     const litryn_text_transition *transition, size_t body,
                                     const incremental_island *islands, size_t island_count,
                                     litryn_syntax_evidence *evidence, bool *unsupported)
{
    litryn_syntax_tree staged;
    litryn_vector ancestors = {0};
    island_sums sums = {0};
    size_t copied = 0;
    size_t rebound = 0;
    litryn_result result = litryn_syntax_storage_init(&staged, tree->allocator);
    if (result == LITRYN_OK)
    {
        litryn_blocks_test_fail_retain(&staged.records, tree->test_record_retain_failure);
        litryn_blocks_test_fail_retain(&staged.ledger, tree->test_ledger_retain_failure);
        result = litryn_vector_init(&ancestors, tree->allocator, sizeof(size_t), _Alignof(size_t));
    }
    for (size_t a = body; result == LITRYN_OK && a != LITRYN_SYNTAX_NONE;
         a = litryn_syntax_parent_entry(tree, a))
    {
        result = litryn_vector_append(&ancestors, &a, 1);
    }
    if (result == LITRYN_OK)
    {
        result = sum_islands(tree, islands, island_count, &sums);
    }
    for (size_t i = ancestors.length; result == LITRYN_OK && i != 0; --i)
    {
        const size_t entry = ((const size_t *)ancestors.data)[i - 1];
        staged.stats.reused_views +=
            litryn_blocks_range_views(&tree->records, copied, entry - copied);
        result = litryn_blocks_share(&staged.records, &tree->records, copied, entry - copied);
        if (result == LITRYN_OK)
        {
            result = publish_ancestor(&staged.records, tree, entry, body, islands, island_count,
                                      &sums, unsupported);
        }
        copied = entry + 1 + litryn_syntax_record_at(tree, entry)->as.node.metadata;
    }
    for (size_t i = 0; result == LITRYN_OK && i < island_count; ++i)
    {
        const incremental_island *island = &islands[i];
        staged.stats.reused_views +=
            litryn_blocks_range_views(&tree->records, copied, island->first - copied);
        result =
            litryn_blocks_share(&staged.records, &tree->records, copied, island->first - copied);
        const size_t new_first = staged.records.count;
        if (result == LITRYN_OK)
        {
            result = litryn_blocks_share(&staged.records, &island->forest.records, 1,
                                         island->forest.records.count - 1);
        }
        if (result == LITRYN_OK && evidence != NULL)
        {
            litryn_syntax_evidence_regions(evidence)[i] =
                (litryn_syntax_evidence_region){.old_first = island->first,
                                                .old_end = island->end,
                                                .new_first = new_first,
                                                .new_end = staged.records.count,
                                                .old_start = island->old_start,
                                                .old_length = island->old_end - island->old_start,
                                                .new_start = island->new_start,
                                                .new_length = island->new_end - island->new_start,
                                                .change_first = island->change_first,
                                                .change_count = island->change_count};
        }
        for (size_t k = 0; result == LITRYN_OK && evidence != NULL && k < island->runs.length; ++k)
        {
            litryn_syntax_run run = ((const litryn_syntax_run *)island->runs.data)[k];
            run.new_first += new_first - 1; /* After the forest's wrapper. */
            result = run.alike ? litryn_vector_append(&evidence->runs, &run, 1) : LITRYN_OK;
        }
        copied = island->end;
        if (result == LITRYN_OK && island->incoming_distance != 0)
        {
            /* Only the restart point changes, with that of a command a paragraph there begins
             * with: their nodes and all in them stay shared. */
            const bool command =
                litryn_syntax_record_at(tree, copied)->as.node.kind == LITRYN_SYNTAX_PARAGRAPH &&
                litryn_syntax_checkpoint_at(tree, copied + 2) != NULL;
            for (size_t k = 0; result == LITRYN_OK && k <= (size_t)command; ++k)
            {
                litryn_syntax_record point = *litryn_syntax_record_at(tree, copied + 1);
                point.as.checkpoint.lookahead_dependency = island->incoming_distance;
                staged.stats.reused_views += litryn_blocks_range_views(&tree->records, copied, 1);
                result = litryn_blocks_share(&staged.records, &tree->records, copied, 1);
                if (result == LITRYN_OK)
                {
                    result = litryn_blocks_append(&staged.records, &point);
                }
                copied += 2;
                ++rebound;
            }
        }
    }
    if (result == LITRYN_OK)
    {
        staged.stats.reused_views +=
            litryn_blocks_range_views(&tree->records, copied, tree->records.count - copied);
        result = litryn_blocks_share(&staged.records, &tree->records, copied,
                                     tree->records.count - copied);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_tokens_ledger(&staged.ledger, &tree->ledger, tree->token_publication,
                                      tokens, transition);
    }
    bool published = false;
    litryn_blocks_work previous_records = {0};
    litryn_blocks_work previous_ledger = {0};
    if (result == LITRYN_OK)
    {
        const litryn_syntax_tree previous = *tree;
        previous_records = previous.records.work;
        previous_ledger = previous.ledger.work;
        staged.publication = tree->publication + 1;
        staged.token_publication = tokens->publication;
        staged.source_revision = transition->new_revision;
        staged.source_length = transition->new_length;
        staged.root = 0;
        staged.stats.bytes = sums.added_bytes - sums.kept_bytes;
        staged.stats.records = sums.added_nodes - sums.kept_nodes;
        staged.stats.reused_records =
            tree->records.total[1] - sums.removed_nodes + sums.kept_nodes - ancestors.length;
        staged.stats.primary_publication = staged.records.work;
        staged.stats.secondary_publication = staged.ledger.work;
        if (evidence != NULL)
        {
            evidence->old_owner = body;
            evidence->new_owner = body;
            evidence->region_count = island_count;
            evidence->boundary_records += ancestors.length + island_count * 4 + rebound;
            evidence->record_views_published = litryn_blocks_view_count(&staged.records);
            evidence->ledger_views_published = litryn_blocks_view_count(&staged.ledger);
        }
        *tree = staged;
        staged = previous;
        published = true;
    }
    litryn_vector_destroy(&ancestors);
    litryn_syntax_storage_destroy(&staged);
    if (published)
    {
        tree->stats.primary_cleanup =
            litryn_blocks_work_delta(staged.records.work, previous_records);
        tree->stats.secondary_cleanup =
            litryn_blocks_work_delta(staged.ledger.work, previous_ledger);
    }
    return result;
}

typedef struct incremental_change_bounds
{
    size_t old_start, old_end, new_start, new_end;
} incremental_change_bounds;

static litryn_result change_bounds(const litryn_text_transition *transition,
                                   incremental_change_bounds *bounds)
{
    size_t old_cursor = 0;
    size_t new_cursor = 0;
    for (size_t i = 0; i < transition->count; ++i)
    {
        const litryn_text_change change = transition->changes[i];
        const size_t gap = change.old_start - old_cursor;
        if (gap > SIZE_MAX - new_cursor || change.new_length > SIZE_MAX - new_cursor - gap)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bounds[i].old_start = change.old_start;
        bounds[i].old_end = change.old_start + change.old_length;
        bounds[i].new_start = new_cursor + gap;
        bounds[i].new_end = bounds[i].new_start + change.new_length;
        old_cursor = bounds[i].old_end;
        new_cursor = bounds[i].new_end;
    }
    return LITRYN_OK;
}

static litryn_result map_new_after_changes(const incremental_change_bounds *bounds, size_t count,
                                           size_t included, size_t position, size_t *out)
{
    const size_t old_cursor = included == 0 ? 0 : bounds[included - 1].old_end;
    const size_t new_cursor = included == 0 ? 0 : bounds[included - 1].new_end;
    if (included > count || position < new_cursor ||
        (included < count && position > bounds[included].new_start) ||
        position - new_cursor > SIZE_MAX - old_cursor)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = old_cursor + (position - new_cursor);
    return LITRYN_OK;
}

static void incremental_island_destroy(incremental_island *island)
{
    litryn_syntax_storage_destroy(&island->forest);
    litryn_vector_destroy(&island->runs);
    *island = (incremental_island){0};
}

static litryn_result adjust_forest_tail(litryn_syntax_tree *forest,
                                        const litryn_syntax_builder *builder, size_t last_child,
                                        bool is_last)
{
    litryn_blocks adjusted;
    litryn_result result;
    if (last_child == LITRYN_SYNTAX_NONE)
    {
        return LITRYN_OK;
    }
    result = litryn_blocks_init(&adjusted, forest->allocator, forest->records.entry_size,
                                forest->records.measure);
    if (result == LITRYN_OK)
    {
        const size_t last_entry =
            ((const litryn_syntax_node_record *)litryn_syntax_table_at(&builder->nodes, last_child))
                ->serial;
        litryn_syntax_record record =
            *(const litryn_syntax_record *)litryn_blocks_get(&forest->records, last_entry);
        record.as.node.last_child = is_last;
        result = litryn_blocks_share(&adjusted, &forest->records, 0, last_entry);
        if (result == LITRYN_OK)
        {
            result = litryn_blocks_append(&adjusted, &record);
        }
        if (result == LITRYN_OK)
        {
            result = litryn_blocks_share(&adjusted, &forest->records, last_entry + 1,
                                         forest->records.count - last_entry - 1);
        }
        if (result == LITRYN_OK)
        {
            const litryn_blocks previous = forest->records;
            forest->records = adjusted;
            adjusted = previous;
        }
    }
    litryn_blocks_destroy(&adjusted);
    return result;
}

/* An edit whose islands are read among the children of one body: its changes in both sources, and
 * what reading them came to. */
struct island_reader
{
    const litryn_syntax_tree *tree;
    const litryn_source *source;
    const litryn_text_transition *transition;
    const incremental_change_bounds *bounds; /* One a change. */
    size_t body;
    size_t read;      /* The new source's bytes read, for islands kept and not. */
    bool unsupported; /* The body does not end where it did: one round it is read instead. */
    bool ended;       /* An island met the source's end, and so would one in any body round it. */
};

/* The changes that end at byte `position` or before it, of the last source or of the new one. */
static size_t changes_before(const island_reader *r, size_t position, bool old)
{
    size_t low = 0;
    size_t high = r->transition->count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if ((old ? r->bounds[middle].old_end : r->bounds[middle].new_end) <= position)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* The last tree's child of a body that begins at byte `position` and was read in the parser state
 * `now`; 0 for none. */
static size_t child_read_in(const litryn_syntax_tree *tree, size_t position,
                            const litryn_syntax_checkpoint *now)
{
    size_t entry =
        position < tree->source_length ? litryn_blocks_find(&tree->records, 0, position) : 0;
    while (entry != 0 && litryn_parser_entry_start(tree, entry) == position)
    {
        const litryn_syntax_checkpoint *point = litryn_syntax_checkpoint_at(tree, entry);
        if (point != NULL && checkpoint_equal(*point, *now))
        {
            return entry;
        }
        entry = litryn_syntax_parent_entry(tree, entry);
    }
    return 0;
}

/* The next children of a body that read as some of the last tree do from parser state `now` on,
 * taken over with all they hold: those bytes stand, and one there began in that state. They end at
 * the first the next change may alter, or at the last of the body they were in, by which what
 * follows a body is read, and *past is the state there. Gives their bytes, which the cursor is
 * still before; 0 for none. */
static size_t take_children(parser *p, size_t parent, litryn_syntax_checkpoint now,
                            litryn_syntax_checkpoint *past)
{
    const island_reader *const r = p->edit;
    size_t position = p->cursor.position;
    if (r == NULL || p->result != LITRYN_OK)
    {
        return 0;
    }
    const size_t count = r->transition->count;
    const size_t passed = changes_before(r, position, false);
    if (map_new_after_changes(r->bounds, count, passed, position, &position) != LITRYN_OK)
    {
        return 0; /* Within a change. */
    }
    const size_t first = child_read_in(r->tree, position, &now);
    const size_t end =
        first == 0 ? 0
                   : litryn_parser_run_end(r->tree, litryn_syntax_parent_entry(r->tree, first),
                                           passed < count ? r->bounds[passed].old_start : SIZE_MAX);
    if (end == LITRYN_SYNTAX_NONE || end <= first)
    {
        return 0;
    }
    const size_t id = begin(p, LITRYN_SYNTAX_CONTENT, p->cursor.position);
    if (p->result != LITRYN_OK)
    {
        return 0;
    }
    litryn_syntax_node_record *kept = node(p, id);
    size_t before[LITRYN_BLOCK_METRICS];
    size_t after[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&r->tree->records, first, before);
    litryn_blocks_prefix(&r->tree->records, end, after);
    kept->kept = true;
    kept->first_child = first;
    kept->last_child = end;
    kept->info.length = after[0] - before[0];
    attach(p, parent, id);
    /* Of the nodes in a run of children only they are no child of another there. */
    node(p, parent)->info.child_count += after[1] - before[1] - (after[3] - before[3]) - 1;
    p->kept_bytes += kept->info.length;
    *past = *litryn_syntax_checkpoint_at(r->tree, end);
    return kept->info.length;
}

/* As take_children of a body with `flow`, whose first child began at byte `start`, the parser then
 * past them. False for none. */
static bool keep_children(parser *p, size_t parent, bool root, size_t start, content_flow flow)
{
    litryn_syntax_checkpoint past;
    const size_t kept =
        p->edit != NULL ? take_children(p, parent, checkpoint(p, root, start, flow), &past) : 0;
    if (kept != 0)
    {
        restore_checkpoint(p, p->cursor.position + kept, past);
    }
    return kept != 0;
}

/* Moves *candidate, an entry of the body, past its children that begin before `old_end`, never
 * past its closing delimiter. */
static void pass_children(const island_reader *r, size_t old_end, size_t *candidate,
                          size_t *removed)
{
    const size_t end = r->body + litryn_syntax_record_at(r->tree, r->body)->as.node.entries;
    while (*candidate < end && litryn_parser_entry_start(r->tree, *candidate) < old_end)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(r->tree, *candidate);
        if (record->as.node.kind == LITRYN_SYNTAX_TOKEN)
        {
            break;
        }
        *candidate += record->as.node.entries;
        ++*removed;
    }
}

/* Whether what stands before a restart point looked ahead up to just there. */
static bool ends_lookahead(const litryn_syntax_checkpoint *c)
{
    return c->lookahead_dependency != 0 && c->lookahead_reach == 0;
}

/* The flow of the body a restart point of its children stands in. */
static content_flow body_flow(const litryn_syntax_checkpoint *state)
{
    return state->flow == CONTENT_FLOW_GOES_ON ? CONTENT_FLOW_PRESENTATION
                                               : (content_flow)state->flow;
}

/* Whether everything from the parser's place on, `old_end` of the last source, reads as it did:
 * at the restart point of entry `candidate`, at the body's closing delimiter, or at the source's
 * end. `literal`: the parser's state in a literal's body, else NULL. *distance: what alone changes
 * at that restart point, its lookahead; else 0. */
static bool island_meets(const island_reader *r, const parser *p,
                         const litryn_syntax_checkpoint *state, const literal_body *literal,
                         size_t content_start, size_t candidate, size_t old_end, bool last,
                         size_t *distance)
{
    const litryn_syntax_tree *tree = r->tree;
    *distance = 0;
    if (candidate == r->body + litryn_syntax_record_at(tree, r->body)->as.node.entries)
    {
        return state->root && p->cursor.position == r->transition->new_length &&
               old_end == r->transition->old_length;
    }
    if (litryn_parser_entry_start(tree, candidate) != old_end)
    {
        return false;
    }
    const litryn_syntax_checkpoint *next = litryn_syntax_checkpoint_at(tree, candidate);
    if (next == NULL)
    {
        /* A delimiter past every change stands, a literal's where none is open. What follows it on
         * its line is read by the line's indentation, and a blank line there by whether what the
         * body ends with is wrong, which no line of a literal is. */
        const litryn_syntax_record *body = litryn_syntax_record_at(tree, r->body);
        const litryn_u32 indent = body->as.node.closing_indent;
        return !state->root && indent != UINT32_MAX && indent == indentation_ahead(p) &&
               (literal != NULL ? literal_closer(p->cursor, literal) != 0
                                : body->as.node.closing_wrong == p->panic) &&
               litryn_syntax_record_at(tree, candidate)->as.node.kind == LITRYN_SYNTAX_TOKEN;
    }
    litryn_syntax_checkpoint now =
        literal != NULL ? literal_point(p, literal, content_start)
                        : checkpoint(p, state->root, content_start, body_flow(state));
    /* A changed line can move the following command. If both probes stop on its initial
     * backslash, no later restart point can depend on either probe. Rebind this one only. */
    if (state->root && last && now.line_start && ends_lookahead(&now) && ends_lookahead(next) &&
        peek(p) == '\\')
    {
        *distance =
            now.lookahead_dependency == next->lookahead_dependency ? 0 : now.lookahead_dependency;
        now.lookahead_dependency = next->lookahead_dependency;
    }
    return checkpoint_equal(*next, now);
}

/* Whether an island that could end at entry `candidate`, having read the changes before
 * `included`, goes on instead: the next change's island would begin before `candidate`, and one
 * over both where this one did. Reading it from there would repeat this one up to here, so it
 * goes on, and one island over many adjacent paragraphs reads them once. */
static bool island_continues(const island_reader *r, size_t included, size_t candidate)
{
    const size_t next =
        included < r->transition->count
            ? litryn_parser_island_start(r->tree, r->body, r->bounds[included].old_start)
            : LITRYN_SYNTAX_NONE;
    return next != LITRYN_SYNTAX_NONE && next < candidate;
}

/* Whether the last source's bytes [was, was + length) stand, and from where on. */
static bool stands_at(const island_reader *r, size_t was, size_t length, size_t *now)
{
    const size_t passed = changes_before(r, was, true);
    *now =
        passed == 0 ? was : r->bounds[passed - 1].new_end + (was - r->bounds[passed - 1].old_end);
    return passed == r->transition->count || was + length <= r->bounds[passed].old_start;
}

/* Whether the new source's bytes at `left` and at `right` are the same, `length` of them. */
static bool same_text(const island_reader *r, size_t left, size_t right, size_t length)
{
    litryn_parser_cursor a;
    bool same = litryn_parser_cursor_init(r->source, r->transition->new_revision, &a) == LITRYN_OK;
    litryn_parser_cursor b = a;
    same = same && litryn_parser_cursor_seek(&a, left) == LITRYN_OK &&
           litryn_parser_cursor_seek(&b, right) == LITRYN_OK;
    for (size_t i = 0; same && i < length; ++i)
    {
        same = litryn_parser_peek(&a, 0) == litryn_parser_peek(&b, 0);
        litryn_parser_advance(&a, 1);
        litryn_parser_advance(&b, 1);
    }
    return same;
}

/* Whether the name at `place` of the last tree's nodes `round` a body, or in a qualified one there,
 * is a call's. */
static bool names_call(const litryn_syntax_tree *tree, const litryn_syntax_surrounding *round,
                       size_t place)
{
    litryn_syntax_kind kind;
    do
    {
        place = round[place].parent;
        kind = litryn_syntax_record_at(tree, round[place].entry)->as.node.kind;
    } while (kind == LITRYN_SYNTAX_QUALIFIED_NAME);
    return kind == LITRYN_SYNTAX_CONSTRUCT;
}

/* Whether what a decision reads round a run's children (litryn_syntax_surroundings) is the same in
 * the body it stood in and in the one it stands in now, whose nodes up to the body the island lies
 * in are in `forest`. */
static litryn_result surroundings_alike(const island_reader *r, const litryn_syntax_tree *forest,
                                        size_t new_start, litryn_syntax_run *run)
{
    litryn_vector was = {0};
    litryn_vector now = {0};
    litryn_result result =
        litryn_vector_init(&was, r->tree->allocator, sizeof(litryn_syntax_surrounding),
                           _Alignof(litryn_syntax_surrounding));
    if (result == LITRYN_OK)
    {
        result = litryn_vector_init(&now, r->tree->allocator, sizeof(litryn_syntax_surrounding),
                                    _Alignof(litryn_syntax_surrounding));
    }
    if (result == LITRYN_OK)
    {
        result = litryn_syntax_surroundings(r->tree, run->old_body, &was);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_syntax_surroundings(
            forest, litryn_syntax_parent_entry(forest, run->new_first), &now);
    }
    const litryn_syntax_surrounding *a = was.data;
    const litryn_syntax_surrounding *b = now.data;
    size_t from = 0; /* The body the island lies in: what is round it is the same. */
    while (result == LITRYN_OK && from < was.length && a[from].entry != r->body)
    {
        ++from;
    }
    run->alike = result == LITRYN_OK && was.length - from == now.length;
    for (size_t i = 1; run->alike && i < now.length; ++i)
    {
        const litryn_syntax_record *x = litryn_syntax_record_at(r->tree, a[from + i].entry);
        const litryn_syntax_record *y = litryn_syntax_record_at(forest, b[i].entry);
        run->alike = x->as.node.kind == y->as.node.kind && x->as.node.flags == y->as.node.flags &&
                     a[from + i].parent == from + b[i].parent;
        if (!run->alike || x->as.node.kind != LITRYN_SYNTAX_NAME)
        {
            continue;
        }
        size_t name;
        if (stands_at(r, litryn_parser_entry_start(r->tree, a[from + i].entry), x->as.node.length,
                      &name))
        {
            run->alike =
                x->as.node.length == y->as.node.length &&
                same_text(r, name, new_start + litryn_parser_entry_start(forest, b[i].entry),
                          x->as.node.length);
        }
        else
        {
            run->alike = run->unnamed = names_call(r->tree, a, from + i);
        }
    }
    litryn_vector_destroy(&now);
    litryn_vector_destroy(&was);
    return result;
}

/* The body's children from the one change `first_change` may alter to where they read as before,
 * past change `minimum_last` at least. LITRYN_ERROR_LIMIT with r->unsupported where they never
 * do inside the body. */
static litryn_result parse_content_island(island_reader *r, size_t first_change,
                                          size_t minimum_last, incremental_island *out)
{
    const litryn_syntax_tree *tree = r->tree;
    const litryn_text_transition *transition = r->transition;
    const size_t first =
        litryn_parser_island_start(tree, r->body, r->bounds[first_change].old_start);
    if (first == LITRYN_SYNTAX_NONE)
    {
        r->unsupported = true;
        return LITRYN_ERROR_LIMIT;
    }
    /* The changes before `first_change` are in the islands before this one, which end where it
     * begins or before: what one of them wrote just there stands before it. An island ends only
     * where the parser's state is the last tree's, with the distance its lookahead spans, so here
     * it is that still. */
    const size_t old_start = litryn_parser_entry_start(tree, first);
    const size_t new_start = first_change == 0
                                 ? old_start
                                 : r->bounds[first_change - 1].new_end +
                                       (old_start - r->bounds[first_change - 1].old_end);
    const litryn_syntax_checkpoint state = *litryn_syntax_checkpoint_at(tree, first);
    *out = (incremental_island){.first = first,
                                .old_start = old_start,
                                .new_start = new_start,
                                .change_first = first_change};
    litryn_result result = litryn_syntax_storage_init(&out->forest, tree->allocator);
    if (result != LITRYN_OK)
    {
        return result;
    }
    litryn_syntax_builder builder;
    parser p = {.tree = &builder,
                .result = litryn_syntax_builder_init(&builder, tree->allocator),
                .edit = r};
    builder.last = tree;
    if (p.result == LITRYN_OK)
    {
        p.result = litryn_parser_cursor_init(r->source, transition->new_revision, &p.cursor);
    }
    if (p.result == LITRYN_OK)
    {
        restore_checkpoint(&p, new_start, state);
        if (p.result == LITRYN_OK && state.content_start && !state.root &&
            r->bounds[first_change].old_start == old_start)
        {
            /* What is written just behind a body's opening may stand on a line that nothing
             * followed on, whose indentation the restart point does not say (indentation_ahead). */
            p.result = litryn_parser_cursor_line(&p.cursor);
        }
        builder.root = begin(&p, LITRYN_SYNTAX_SOURCE, new_start);
    }
    size_t content_start = state.content_start ? new_start : SIZE_MAX;
    if (p.result == LITRYN_OK && state.root && content_start == 0 &&
        litryn_parser_matches(p.cursor, "\xef\xbb\xbf"))
    {
        leaf(&p, builder.root, LITRYN_SYNTAX_TRIVIA, 3);
        p.cursor.line_start = p.cursor.position;
        p.cursor.line_prefix = true;
        content_start = p.cursor.position;
    }
    const bool in_literal = state.flow >= CONTENT_FLOW_LITERAL;
    literal_body literal = in_literal ? literal_at(&state) : (literal_body){0};
    size_t included = minimum_last + 1;
    size_t candidate = first;
    size_t old_end = 0;
    bool converged = false;
    for (bool begun = !state.root; p.result == LITRYN_OK; begun = true)
    {
        /* Where the body or the source ends, what a change took away just there was its last. */
        const bool ends = peek(&p) < 0 || (in_literal ? literal_closer(p.cursor, &literal) != 0
                                                      : !state.root && peek(&p) == '}');
        while (included < transition->count &&
               (r->bounds[included].new_start < p.cursor.position ||
                (ends && r->bounds[included].new_end == p.cursor.position)))
        {
            ++included;
        }
        if (begun && p.cursor.position >= r->bounds[included - 1].new_end &&
            map_new_after_changes(r->bounds, transition->count, included, p.cursor.position,
                                  &old_end) == LITRYN_OK)
        {
            pass_children(r, old_end, &candidate, &out->removed_children);
            converged =
                island_meets(r, &p, &state, in_literal ? &literal : NULL, content_start, candidate,
                             old_end, included == transition->count, &out->incoming_distance) &&
                !island_continues(r, included, candidate);
        }
        if (converged || ends || (state.inline_text && paragraph_end_at(&p)))
        {
            break;
        }
        if (in_literal)
        {
            literal_line(&p, builder.root, content_start, &literal);
        }
        else
        {
            content_child(&p, builder.root, state.root, content_start, body_flow(&state), true);
        }
    }
    result = p.result;
    if (result == LITRYN_OK)
    {
        r->read += p.cursor.position - new_start - p.kept_bytes;
        r->ended = !converged && peek(&p) < 0;
        r->unsupported = !converged;
        result = converged ? LITRYN_OK : LITRYN_ERROR_LIMIT;
    }
    if (result == LITRYN_OK)
    {
        const litryn_syntax_record *body = litryn_syntax_record_at(tree, r->body);
        finish(&p, builder.root);
        out->end = candidate;
        out->old_end = old_end;
        out->new_end = p.cursor.position;
        out->added_children = node(&p, builder.root)->info.child_count;
        out->change_count = included - first_change;
        const size_t last_child = node(&p, builder.root)->last_child;
        result =
            litryn_syntax_freeze(&out->forest.records, &builder, builder.root, body->as.node.depth);
        if (result == LITRYN_OK)
        {
            result = adjust_forest_tail(&out->forest, &builder, last_child,
                                        candidate == r->body + body->as.node.entries);
        }
        out->runs = builder.runs;
        builder.runs = (litryn_vector){0};
        for (size_t i = 0; result == LITRYN_OK && i < out->runs.length; ++i)
        {
            result = surroundings_alike(r, &out->forest, new_start,
                                        (litryn_syntax_run *)out->runs.data + i);
        }
    }
    litryn_syntax_builder_destroy(&builder);
    if (result != LITRYN_OK)
    {
        incremental_island_destroy(out);
    }
    return result;
}

/* Every change read again among the body's children, each run of those it touches an island, and
 * the tree published with them; as parse_content_island where one does not end inside the body. */
static litryn_result update_islands(litryn_syntax_tree *tree, const litryn_token_stream *tokens,
                                    island_reader *r, litryn_syntax_evidence *evidence)
{
    const size_t count = r->transition->count;
    litryn_vector islands;
    litryn_result result = litryn_vector_init(&islands, tree->allocator, sizeof(incremental_island),
                                              _Alignof(incremental_island));
    size_t change = 0;
    while (result == LITRYN_OK && change < count)
    {
        incremental_island island = {0};
        size_t minimum_last = change;
        for (;;)
        {
            result = parse_content_island(r, change, minimum_last, &island);
            if (result != LITRYN_OK)
            {
                break;
            }
            const size_t next = island.change_first + island.change_count;
            const size_t next_first =
                next < count ? litryn_parser_island_start(tree, r->body, r->bounds[next].old_start)
                             : LITRYN_SYNTAX_NONE;
            if (next_first == LITRYN_SYNTAX_NONE || next_first >= island.end)
            {
                break;
            }
            incremental_island_destroy(&island);
            minimum_last = next;
        }
        if (result == LITRYN_OK)
        {
            change = island.change_first + island.change_count;
            result = litryn_vector_append(&islands, &island, 1);
            if (result != LITRYN_OK)
            {
                incremental_island_destroy(&island);
            }
        }
    }
    if (result == LITRYN_OK)
    {
        result = publish_islands(tree, tokens, r->transition, r->body, islands.data, islands.length,
                                 evidence, &r->unsupported);
    }
    for (size_t i = 0; i < islands.length; ++i)
    {
        incremental_island_destroy(&((incremental_island *)islands.data)[i]);
    }
    litryn_vector_destroy(&islands);
    return result;
}

/* An edit read again in the innermost body whose children then end where they did: the one that
 * holds every change, or, where what the edit wrote closes or opens a body, one round it, out to
 * the source. *local false where the source has to be read whole. What failed attempts read stays
 * below the source's length and one attempt more. */
static litryn_result update_locally(litryn_syntax_tree *tree, const litryn_source *source,
                                    const litryn_token_stream *tokens,
                                    const litryn_text_transition *transition,
                                    litryn_syntax_evidence *evidence, bool *local)
{
    const size_t start = transition->changes[0].old_start;
    const litryn_text_change last = transition->changes[transition->count - 1];
    litryn_vector bounds;
    *local = false;
    litryn_result result =
        litryn_vector_init(&bounds, tree->allocator, sizeof(incremental_change_bounds),
                           _Alignof(incremental_change_bounds));
    for (size_t i = 0; result == LITRYN_OK && i < transition->count; ++i)
    {
        const incremental_change_bounds empty = {0};
        result = litryn_vector_append(&bounds, &empty, 1);
    }
    if (result == LITRYN_OK)
    {
        result = change_bounds(transition, bounds.data);
    }
    island_reader r = {
        .tree = tree,
        .source = source,
        .transition = transition,
        .bounds = bounds.data,
        .body = litryn_parser_body_around(tree, start, last.old_start + last.old_length)};
    for (bool inside = true; result == LITRYN_OK && !*local && inside;)
    {
        r.unsupported =
            r.body != 0 && litryn_parser_successor_lookahead_crosses(tree, r.body, start);
        if (!r.unsupported)
        {
            result = update_islands(tree, tokens, &r, evidence);
            *local = result == LITRYN_OK;
        }
        if (r.unsupported && !*local)
        {
            result = LITRYN_OK;
            inside = r.body != 0;
            r.body = !inside || r.ended || r.read > transition->new_length
                         ? 0
                         : litryn_parser_body_outside(tree, r.body);
        }
    }
    if (*local)
    {
        tree->stats.reparsed_bytes = r.read - tree->stats.bytes;
    }
    litryn_vector_destroy(&bounds);
    return result;
}

litryn_result litryn_syntax_update_staged(litryn_syntax_tree *tree, const litryn_source *source,
                                          const litryn_token_stream *tokens,
                                          const litryn_text_transition *transition,
                                          litryn_syntax_evidence *evidence)
{
    litryn_result result = litryn_text_transition_validate(transition);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (tree == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (tree->publication == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    result = validate_input(source, tokens, transition->new_revision);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (tree->source_revision != transition->old_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (tree->source_length != transition->old_length ||
        litryn_source_length(source) != transition->new_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool local = false;
    result = update_locally(tree, source, tokens, transition, evidence, &local);
    if (result == LITRYN_OK && !local)
    {
        result = litryn_syntax_tree_parse(tree, source, tokens, transition->new_revision);
        if (result == LITRYN_OK)
        {
            tree->stats.full_fallback = true;
            tree->stats.escalations = 1;
        }
        if (result == LITRYN_OK && evidence != NULL)
        {
            evidence->full_fallback = true;
            evidence->region_count = 0;
            evidence->record_views_published = litryn_blocks_view_count(&tree->records);
            evidence->ledger_views_published = litryn_blocks_view_count(&tree->ledger);
        }
    }
    return result;
}

litryn_result litryn_syntax_tree_update(litryn_syntax_tree *tree, const litryn_source *source,
                                        const litryn_token_stream *tokens,
                                        const litryn_text_transition *transition)
{
    return litryn_syntax_update_staged(tree, source, tokens, transition, NULL);
}
