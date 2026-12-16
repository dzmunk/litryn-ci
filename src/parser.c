#include "command_names.h"
#include "parser_cursor.h"
#include "syntax_internal.h"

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
    CONTENT_FLOW_PRESENTATION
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
    binding_context binding;
    bool panic;
    bool lookahead_exact;  /* Restarts may retain only the incoming start. */
    bool body_code;        /* The next Content body belongs to a code-body owner. */
    bool body_row;         /* The next Content body is a \\row's: a `|` there ends a cell. */
    bool body_inline;      /* The next Content body is inline text: it ends at a blank line. */
    bool inline_text;      /* The innermost open body is inline text. */
    bool neutral_disabled; /* Private matched full-scanner benchmark control. */
    bool value_call;       /* The next construct is a call written as an option value. */
    text_value text;
    bool unremembered; /* Private comparison control: look ahead without the memo. */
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
static size_t parse_literal(parser *p);
static size_t parse_arguments(parser *p);
static size_t parse_inline_math(parser *p);
static bool standalone_ahead(parser *p);
static size_t parse_formatting(parser *p, litryn_syntax_kind kind, litryn_parser_cursor name_end,
                               content_flow flow);
static void content_child(parser *p, size_t parent, bool root, size_t start, content_flow flow,
                          bool checkpointed);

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

/* A deliberately strict subset of the existing prose scanner's neutral bytes.
 * Punctuation/control candidates are excluded even when canonically literal. */
static bool neutral_byte(int c)
{
    return c >= 0x80 || letter(c) || digit(c) || horizontal(c) || c == 0;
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

/* The built-in command's flow at the cursor, or contextual: its name read once (the longest run
 * of name bytes after the backslash, as exact_unqualified_command ends a name, not before a dot a
 * letter follows) and compared with each catalog name, rather than the cursor matched name by name.
 */
static command_flow command_flow_at(litryn_parser_cursor cursor)
{
    char name[16];
    size_t length = 0;
    if (litryn_parser_peek(&cursor, 0) != '\\')
    {
        return COMMAND_FLOW_CONTEXTUAL;
    }
    litryn_parser_advance(&cursor, 1);
    while (name_continues(&cursor))
    {
        if (length == sizeof(name))
        {
            return COMMAND_FLOW_CONTEXTUAL; /* Longer than every catalog name. */
        }
        name[length++] = (char)litryn_parser_peek(&cursor, 0);
        litryn_parser_advance(&cursor, 1);
    }
    if (length == 0 || qualifies(&cursor))
    {
        return COMMAND_FLOW_CONTEXTUAL;
    }
#define FLOW(text, flow, syntax, core) \
    if (length == sizeof(text) - 1 && !memcmp(name, text, length)) \
    { \
        return COMMAND_FLOW_##flow; \
    }
    LITRYN_COMMAND_CATALOG(FLOW)
#undef FLOW
    return COMMAND_FLOW_CONTEXTUAL;
}

/* Owners whose bodies hold declarations or visual children, not text: there a
 * comment may follow code on the same line. Decided by built-in names only. */
static bool code_body_at(litryn_parser_cursor cursor)
{
    static const char *const owners[] = {"page", "spread", "group", "artwork", "list", "table"};
    for (size_t i = 0; i < sizeof(owners) / sizeof(owners[0]); ++i)
    {
        if (exact_unqualified_command(cursor, owners[i], NULL))
        {
            return true;
        }
    }
    return false;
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
        p->lookahead_exact = true;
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
        if (elements == 1 && !had_comma && numeric_node(p, first_value))
        {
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
        id = parse_literal(p);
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
    size_t examined = 1;
    if (litryn_parser_peek(&cursor, 0) == '[')
    {
        litryn_parser_cursor scan = cursor;
        litryn_parser_advance(&scan, 1);
        while (litryn_parser_peek(&scan, 0) == '=')
        {
            litryn_parser_advance(&scan, 1);
        }
        examined = scan.position - cursor.position + 1;
    }
    lookahead_dependency(p, cursor.position + examined);
    return found;
}

/* Opaque literal group, like a Lua body: no frame or nested grammar; the first
 * same-level closer ends it. When a line ending follows the opener, that line
 * ending and one immediately before the closer belong to the delimiters. An
 * unterminated group owns through EOF. */
static size_t parse_literal(parser *p)
{
    size_t level = 0;
    size_t width = 0;
    const size_t start = p->cursor.position;
    const size_t id = begin(p, LITRYN_SYNTAX_LITERAL, start);
    if (!lua_long_delimiter(p->cursor, '[', &level, &width))
    {
        p->result = LITRYN_ERROR_INVALID_ARGUMENT;
        return id;
    }
    leaf(p, id, LITRYN_SYNTAX_TOKEN, width);
    const size_t opener_newline = p->result == LITRYN_OK ? litryn_parser_newline(&p->cursor) : 0;
    if (opener_newline != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, opener_newline);
    }
    litryn_parser_cursor scan = p->cursor;
    size_t newline_start = SIZE_MAX;
    size_t newline_length = 0;
    size_t closer_width = 0;
    while (p->result == LITRYN_OK && litryn_parser_peek(&scan, 0) >= 0)
    {
        size_t closer_level;
        const size_t newline = litryn_parser_newline(&scan);
        if (newline != 0)
        {
            newline_start = scan.position;
            newline_length = newline;
            litryn_parser_advance(&scan, newline);
            continue;
        }
        if (litryn_parser_peek(&scan, 0) == ']' &&
            lua_long_delimiter(scan, ']', &closer_level, &closer_width) && closer_level == level)
        {
            break;
        }
        closer_width = 0;
        litryn_parser_advance(&scan, 1);
    }
    size_t payload_end = scan.position;
    const bool closing_newline =
        closer_width != 0 && opener_newline != 0 && newline_start != SIZE_MAX &&
        newline_start + newline_length == scan.position && newline_start >= p->cursor.position;
    if (closing_newline)
    {
        payload_end = newline_start;
    }
    if (payload_end != p->cursor.position)
    {
        leaf(p, id, LITRYN_SYNTAX_LITERAL_PAYLOAD, payload_end - p->cursor.position);
    }
    if (closing_newline)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, newline_length);
    }
    if (closer_width != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_TOKEN, closer_width);
    }
    else if (p->result == LITRYN_OK)
    {
        const size_t closer = begin(p, LITRYN_SYNTAX_MISSING, p->cursor.position);
        if (p->result == LITRYN_OK)
        {
            node(p, closer)->info.flags = LITRYN_SYNTAX_FLAG_MISSING;
            node(p, closer)->info.expected = LITRYN_SYNTAX_EXPECT_BYTE;
            node(p, closer)->info.expected_byte = ']';
            attach(p, id, closer);
            diagnose(p, id, LITRYN_SYNTAX_DIAG_UNTERMINATED_LITERAL, start, width);
        }
    }
    return finish(p, id);
}

/* Count direct inputs only. Each opened group uses the ordinary content parser;
 * sibling inputs do not consume another recursive activation. */
/* Commands whose braced body is literal: braces only nest, nothing else is markup. */
static bool brace_literal_at(litryn_parser_cursor cursor)
{
    return exact_unqualified_command(cursor, "verb", NULL) ||
           exact_unqualified_command(cursor, "verbatim", NULL) ||
           exact_unqualified_command(cursor, "equation", NULL);
}

/* A literal braced body: opener {, optional opener line-ending TRIVIA, payload,
 * optional closing line-ending TRIVIA, closer } at depth zero or MISSING. As with
 * long-bracket groups, a line ending right after { and one right before } belong
 * to the delimiters. Unterminated, it owns through end of input. */
static size_t parse_brace_literal(parser *p)
{
    const size_t start = p->cursor.position;
    const size_t id = begin(p, LITRYN_SYNTAX_LITERAL, start);
    leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
    const size_t opener_newline = p->result == LITRYN_OK ? litryn_parser_newline(&p->cursor) : 0;
    if (opener_newline != 0)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, opener_newline);
    }
    litryn_parser_cursor scan = p->cursor;
    size_t newline_start = SIZE_MAX;
    size_t newline_length = 0;
    size_t depth = 0;
    bool closed = false;
    while (p->result == LITRYN_OK && litryn_parser_peek(&scan, 0) >= 0)
    {
        const size_t newline = litryn_parser_newline(&scan);
        if (newline != 0)
        {
            newline_start = scan.position;
            newline_length = newline;
            litryn_parser_advance(&scan, newline);
            continue;
        }
        const int byte = litryn_parser_peek(&scan, 0);
        if (byte == '}' && depth == 0)
        {
            closed = true;
            break;
        }
        depth = byte == '{' ? depth + 1 : byte == '}' ? depth - 1 : depth;
        litryn_parser_advance(&scan, 1);
    }
    size_t payload_end = scan.position;
    const bool closing_newline = closed && opener_newline != 0 && newline_start != SIZE_MAX &&
                                 newline_start + newline_length == scan.position &&
                                 newline_start >= p->cursor.position;
    if (closing_newline)
    {
        payload_end = newline_start;
    }
    if (payload_end != p->cursor.position)
    {
        leaf(p, id, LITRYN_SYNTAX_LITERAL_PAYLOAD, payload_end - p->cursor.position);
    }
    if (closing_newline)
    {
        leaf(p, id, LITRYN_SYNTAX_TRIVIA, newline_length);
    }
    if (closed)
    {
        leaf(p, id, LITRYN_SYNTAX_TOKEN, 1);
    }
    else if (p->result == LITRYN_OK)
    {
        const size_t closer = begin(p, LITRYN_SYNTAX_MISSING, p->cursor.position);
        if (p->result == LITRYN_OK)
        {
            node(p, closer)->info.flags = LITRYN_SYNTAX_FLAG_MISSING;
            node(p, closer)->info.expected = LITRYN_SYNTAX_EXPECT_BYTE;
            node(p, closer)->info.expected_byte = '}';
            attach(p, id, closer);
            diagnose(p, id, LITRYN_SYNTAX_DIAG_UNTERMINATED_LITERAL, start, 1);
        }
    }
    return finish(p, id);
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

static size_t content_arguments(parser *p, size_t owner, content_flow flow, size_t count,
                                size_t limit, bool lua, bool code, bool brace_literal, bool row,
                                bool inline_text)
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
        const size_t group = literal             ? parse_literal(p)
                             : brace_literal     ? parse_brace_literal(p)
                             : lua && count == 0 ? parse_lua_body(p)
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
    /* \\format and its one-property short forms take exactly one body. */
    const bool style = exact_unqualified_command(p->cursor, "format", NULL) ||
                       exact_unqualified_command(p->cursor, "color", NULL) ||
                       exact_unqualified_command(p->cursor, "nobreak", NULL);
    const content_flow body_flow = command_body_flow(p->cursor);
    const text_value text = p->text;
    const text_value options = page_owner_at(p->cursor) ? TEXT_VALUE_OPTIONS : TEXT_VALUE_NONE;
    const bool code_body = code_body_at(p->cursor);
    /* A `|` directly in a \\row's body ends a cell (LANGUAGE §8): by the built-in name only. */
    const bool row_body = exact_unqualified_command(p->cursor, "row", NULL);
    const bool inline_body = inline_body_at(p->cursor);
    const bool brace_literal_body = brace_literal_at(p->cursor);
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
    const bool space = exact_unqualified_command(p->cursor, "space", NULL);
    /* `\\tab` is a tab character (LANGUAGE §4): an explicit space that takes no kind. */
    const bool tab = exact_unqualified_command(p->cursor, "tab", NULL);
    const bool hard_break = exact_unqualified_command(p->cursor, "newline", NULL);
    const bool blankline = exact_unqualified_command(p->cursor, "blankline", NULL);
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
    content_count = content_arguments(p, id, body_flow, 0, limit, lua_body, code_body,
                                      brace_literal_body, row_body, inline_body);
    if ((lua || style) && content_count == 0)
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

typedef struct inline_state
{
    size_t owner;
    bool neutral;
} inline_state;

static size_t inline_parent(const inline_state *state)
{
    return state->owner;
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

static void parse_inline_line(parser *p, inline_state *state, bool root);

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
            attach(p, id, parse_literal(p));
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
    while (p->result == LITRYN_OK && peek(p) >= 0 && peek(p) != '}' && !paragraph_end_at(p))
    {
        content_child(p, id, false, open_end.position, flow, false);
    }
    p->inline_text = outer_inline;
    close_frame(p, id);
    p->cursor.code = outer_code;
    p->cursor.row = outer_row;
    p->binding = previous_binding;
    p->construct_indent = previous_indent;
    --p->depth;
    return finish(p, id);
}

static void parse_inline_line(parser *p, inline_state *state, bool root)
{
    while (p->result == LITRYN_OK && peek(p) >= 0 && litryn_parser_newline(&p->cursor) == 0)
    {
        litryn_parser_cursor end;
        bool raw_neutral = state->neutral;
        state->neutral = false;
        const bool block_child = block_command_prefix(p->cursor) == 0;
        if (block_child || (p->cursor.row && peek(p) == '|'))
        {
            break; /* A row's `|` ends its cell's paragraph (LANGUAGE §8). */
        }
        if (litryn_parser_comment_opens(p->cursor))
        {
            end = p->cursor;
            litryn_parser_comment(&end);
            p->cursor.length = end.length;
            leaf(p, inline_parent(state), LITRYN_SYNTAX_COMMENT, end.position - p->cursor.position);
        }
        else if (peek(p) == '\\')
        {
            const int next = litryn_parser_peek(&p->cursor, 1);
            const size_t child = letter(next)  ? parse_construct(p)
                                 : next == '(' ? parse_inline_math(p)
                                               : parse_prose_escape(p);
            attach(p, inline_parent(state), child);
        }
        else if (peek(p) == '}')
        {
            if (!root)
            {
                break;
            }
            unexpected(p, inline_parent(state), 1);
        }
        else if ((peek(p) == '^' || peek(p) == '_') && litryn_parser_peek(&p->cursor, 1) == '{')
        {
            /* A fixed wrapper as \\strong is: its `^{` or `_{` header, its text, its `}`. */
            litryn_parser_cursor marker_end = p->cursor;
            litryn_parser_advance(&marker_end, 1);
            attach(p, inline_parent(state),
                   parse_formatting(
                       p, peek(p) == '^' ? LITRYN_SYNTAX_SUPERSCRIPT : LITRYN_SYNTAX_SUBSCRIPT,
                       marker_end, CONTENT_FLOW_PRESENTATION));
        }
        else if (peek(p) == '{')
        {
            /* In text, a `{` no command body, prose script, maths or literal body took opens no
             * group of its own (LANGUAGE §2): the group is kept and parsed for recovery, and
             * located. In code (the root and visual bodies), which admits no text, the reader of
             * that code locates it. */
            const bool text = !p->cursor.code;
            const size_t group_start = p->cursor.position;
            const size_t group = parse_content(p, false);
            if (text)
            {
                diagnose(p, group, LITRYN_SYNTAX_DIAG_BARE_GROUP, group_start,
                         p->cursor.position - group_start);
            }
            attach(p, inline_parent(state), group);
        }
        else
        {
            end = p->cursor;
            do
            {
                const int byte = litryn_parser_peek(&end, 0);
                raw_neutral = raw_neutral && neutral_byte(byte);
                litryn_parser_advance(&end, 1);
            } while (litryn_parser_peek(&end, 0) >= 0 && litryn_parser_newline(&end) == 0 &&
                     litryn_parser_peek(&end, 0) != '\\' && !litryn_parser_comment_opens(end) &&
                     litryn_parser_peek(&end, 0) != '{' && litryn_parser_peek(&end, 0) != '}' &&
                     !(end.row && litryn_parser_peek(&end, 0) == '|') &&
                     !((litryn_parser_peek(&end, 0) == '^' || litryn_parser_peek(&end, 0) == '_') &&
                       litryn_parser_peek(&end, 1) == '{'));
            if (end.position == p->cursor.position)
            {
                litryn_parser_advance(&end, 1);
            }
            leaf(p, inline_parent(state), LITRYN_SYNTAX_RAW_CONTENT,
                 end.position - p->cursor.position);
            state->neutral = raw_neutral;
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
    attach(p, id, parse_construct(p));
    /* Classification and publication use the same owned trivia scan. Only
     * comment interiors may cross a physical newline; visible suffixes keep
     * the command inline. */
    trivia(p, id, true);
    const size_t newline = litryn_parser_newline(&p->cursor);
    if (peek(p) >= 0 && newline == 0)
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

/* A standalone construct parsed once at the cursor into *out, kept when it is one (nothing but
 * trivia after it on its line); otherwise every node, diagnostic and checkpoint it made and the
 * parser's state are restored, a failed allocation kept, and it returns false. Parsing once,
 * never a trial and then again, keeps a nested construct's cost linear in its depth. */
static bool standalone_parse(parser *p, size_t *out)
{
    if (!standalone_candidate(p))
    {
        return false;
    }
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

/* Whether a standalone construct begins at the cursor (a paragraph's next line), parsed on a
 * copy and rolled back. Its verdict is remembered for this position and parser state (kept
 * across roll backs: a function of them), so the paragraphs of constructs nested in constructs,
 * each looking ahead at the next, look at each one once: nested d deep, about d^2 / 2 parses of
 * a level, never 2^d. */
static bool standalone_ahead(parser *p)
{
    const litryn_syntax_lookahead key = lookahead_key(p);
    if (p->result == LITRYN_OK && !p->unremembered && p->tree->lookahead.length != 0)
    {
        const litryn_syntax_lookahead *known = lookahead_slot(&p->tree->lookahead, &key);
        if (known->verdict != 0)
        {
            return known->verdict == 2;
        }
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

static size_t parse_paragraph(parser *p, bool root, bool *neutral, unsigned char *ending,
                              size_t owner)
{
    const bool compact = owner != LITRYN_SYNTAX_NONE;
    const size_t id = compact ? owner : begin(p, LITRYN_SYNTAX_PARAGRAPH, p->cursor.position);
    inline_state state = {
        .owner = id,
        .neutral = !p->neutral_disabled && root && p->depth == 1 && p->cursor.line_prefix &&
                   p->cursor.position == p->cursor.line_start && !horizontal(peek(p)),
    };
    do
    {
        parse_inline_line(p, &state, root);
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
                *ending = newline == 2 ? 3u : peek(p) == '\r' ? 2u : 1u;
                leaf(p, id, compact ? LITRYN_SYNTAX_SOFT_NEWLINE : LITRYN_SYNTAX_TRIVIA, newline);
                break;
            }
            if (p->result != LITRYN_OK)
            {
                break;
            }
            state.neutral = false;
            leaf(p, inline_parent(&state), LITRYN_SYNTAX_SOFT_NEWLINE, newline);
            comment_lines(p, inline_parent(&state), next.position, true);
        }
    } while (p->result == LITRYN_OK && peek(p) >= 0 && (root || peek(p) != '}'));
    if (p->result == LITRYN_OK)
    {
        const size_t children = node(p, id)->info.child_count;
        *neutral = state.neutral && children == (*ending == 0 ? 1u : 2u) && !p->panic;
    }
    return compact ? id : finish(p, id);
}

static litryn_syntax_checkpoint checkpoint(const parser *p, bool root, size_t content_start,
                                           content_flow flow)
{
    litryn_syntax_checkpoint c = {0};
    if (p->cursor.position <= p->lookahead_end && p->lookahead_start < p->cursor.position)
    {
        c.lookahead_dependency = p->cursor.position - p->lookahead_start;
        c.lookahead_boundary = p->lookahead_exact && p->cursor.position == p->lookahead_end;
    }
    c.column = p->cursor.position - p->cursor.line_start;
    c.indentation = p->cursor.indentation;
    c.construct_indent = p->construct_indent;
    c.depth = (unsigned char)p->depth;
    c.frame_count = (unsigned char)p->frame_count;
    c.previous = p->cursor.previous;
    c.line_prefix = p->cursor.line_prefix;
    c.code = p->cursor.code;
    c.row = p->cursor.row;
    c.content_start = p->cursor.position == content_start;
    c.root = root;
    c.flow = (unsigned char)flow;
    for (size_t i = 0; i < p->frame_count; ++i)
    {
        const litryn_u64 code = p->closers[i] == ')' ? 0u : p->closers[i] == ']' ? 1u : 2u;
        c.closers[i / 32] |= code << ((i % 32) * 2);
    }
    return c;
}

static void content_child(parser *p, size_t parent, bool root, size_t start, content_flow flow,
                          bool checkpointed)
{
    const bool compact = flow == CONTENT_FLOW_PRESENTATION;
    const size_t owner = compact ? parent : LITRYN_SYNTAX_NONE;
    litryn_syntax_checkpoint c = checkpoint(p, root, start, flow);
    const size_t previous_checkpoint = p->checkpoint_start;
    if (checkpointed)
    {
        p->checkpoint_start = p->cursor.position;
    }
    size_t child = LITRYN_SYNTAX_NONE;
    p->panic = false;
    const size_t flow_prefix = block_command_prefix(p->cursor);
    litryn_parser_cursor comment_end = p->cursor;
    if (comment_line(&comment_end))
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
    else if (p->cursor.position == p->cursor.line_start)
    {
        const content_block_kind kind = inspect_block(p);
        switch (kind)
        {
            case CONTENT_BLOCK_BLANK:
                child = parse_blank_line(p);
                break;
            case CONTENT_BLOCK_PARAGRAPH:
            default:
                if (!standalone_parse(p, &child))
                {
                    child = parse_paragraph(p, root, &c.neutral_raw, &c.neutral_ending, owner);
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
        child = !compact && inspect_line(p, p->cursor).blank
                    ? parse_blank_line(p)
                    : parse_paragraph(p, root, &c.neutral_raw, &c.neutral_ending, owner);
    }
    if (p->result == LITRYN_OK)
    {
        if (child != parent)
        {
            attach(p, parent, child);
        }
        if (checkpointed)
        {
            node(p, child)->checkpoint = p->tree->checkpoints.length;
            append(p, &p->tree->checkpoints, &c);
        }
    }
    p->checkpoint_start = previous_checkpoint;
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
    while (peek(p) >= 0 && (root || peek(p) != '}') && !(inline_text && paragraph_end_at(p)))
    {
        /* Transparent flow depends on separators and surrounding content. Restart
         * its source owner rather than publishing an isolated child checkpoint. */
        content_child(p, id, root, start, flow, flow != CONTENT_FLOW_PRESENTATION);
    }
    p->inline_text = outer_inline;
    p->text = outer_text;
    if (!root)
    {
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
    p.neutral_disabled = tree->test_disable_neutral;
    p.unremembered = tree->test_disable_lookahead_memo;
    staged.test_disable_neutral = tree->test_disable_neutral;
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

static size_t entry_start(const litryn_syntax_tree *t, size_t e)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&t->records, e, prefix);
    return prefix[0];
}

/* A restart checkpoint stores its lookahead dependency as a relative distance.
 * Reused successors keep that distance, so an edit inside an unchanged owner's
 * span (for example nested Content or a neutral Paragraph) would leave it stale.
 * Report whether the Content sibling following entry depends on lookahead that
 * began at or before position. */
static bool next_depends_through(const litryn_syntax_tree *t, size_t entry, size_t position)
{
    const size_t parent = litryn_syntax_parent_entry(t, entry);
    const size_t next = entry + litryn_syntax_record_at(t, entry)->as.node.entries;
    if (parent == LITRYN_SYNTAX_NONE || next >= t->records.count ||
        litryn_syntax_parent_entry(t, next) != parent)
    {
        return false;
    }
    const litryn_syntax_checkpoint *c = litryn_syntax_checkpoint_at(t, next);
    if (c == NULL || c->lookahead_dependency == 0)
    {
        return false;
    }
    const size_t start = entry_start(t, next);
    return c->lookahead_dependency > start || start - c->lookahead_dependency <= position;
}

/* The same test at entry's level and every ancestor level. */
static bool successor_lookahead_crosses(const litryn_syntax_tree *t, size_t entry, size_t position)
{
    for (size_t e = entry; e != LITRYN_SYNTAX_NONE; e = litryn_syntax_parent_entry(t, e))
    {
        if (next_depends_through(t, e, position))
        {
            return true;
        }
    }
    return false;
}

static bool checkpoint_equal(litryn_syntax_checkpoint a, litryn_syntax_checkpoint b)
{
    return a.column == b.column && a.indentation == b.indentation &&
           a.construct_indent == b.construct_indent && a.closers[0] == b.closers[0] &&
           a.closers[1] == b.closers[1] && a.depth == b.depth && a.frame_count == b.frame_count &&
           a.previous == b.previous && a.line_prefix == b.line_prefix &&
           a.content_start == b.content_start && a.root == b.root && a.flow == b.flow &&
           a.code == b.code && a.row == b.row && a.lookahead_boundary == b.lookahead_boundary &&
           a.lookahead_dependency == b.lookahead_dependency;
}

static size_t island_start_local(const litryn_syntax_tree *t, size_t first, size_t end)
{
    size_t e;
    if (t->source_length == 0)
    {
        return LITRYN_SYNTAX_NONE;
    }
    e = litryn_blocks_find(&t->records, 0, first == 0 ? 0 : first - 1);
    while (e != LITRYN_SYNTAX_NONE)
    {
        const litryn_syntax_record *r = litryn_syntax_record_at(t, e);
        const size_t parent = litryn_syntax_parent_entry(t, e);
        const size_t parent_end =
            parent == LITRYN_SYNTAX_NONE
                ? 0
                : entry_start(t, parent) + litryn_syntax_record_at(t, parent)->as.node.length;
        if (litryn_syntax_checkpoint_at(t, e) != NULL &&
            (end < parent_end || (parent == 0 && end == parent_end)))
        {
            const litryn_syntax_checkpoint *dependency = litryn_syntax_checkpoint_at(t, e);
            if (dependency->lookahead_dependency != 0)
            {
                const size_t start = entry_start(t, e);
                if (dependency->lookahead_dependency > start)
                {
                    return LITRYN_SYNTAX_NONE;
                }
                const size_t target = start - dependency->lookahead_dependency;
                e = litryn_blocks_find(&t->records, 0, target);
                while (e != LITRYN_SYNTAX_NONE &&
                       (entry_start(t, e) != target || litryn_syntax_checkpoint_at(t, e) == NULL))
                {
                    e = litryn_syntax_parent_entry(t, e);
                }
                /* A dependency owner without its own recorded dependency still
                 * needs the preceding-child rule below: its predecessor decided
                 * where it ended by inspecting the owner's first line. */
                if (e == LITRYN_SYNTAX_NONE ||
                    litryn_syntax_checkpoint_at(t, e)->lookahead_dependency != 0)
                {
                    return e;
                }
                r = litryn_syntax_record_at(t, e);
            }
            const size_t start = entry_start(t, e);
            /* Include a preceding Content child: suffix attachment can look
             * through an unconsumed trivia child into the edited region. */
            if (start != 0)
            {
                size_t previous = litryn_blocks_find(&t->records, 0, start - 1);
                while (previous != LITRYN_SYNTAX_NONE &&
                       litryn_syntax_record_at(t, previous)->as.node.depth > r->as.node.depth)
                {
                    previous = litryn_syntax_parent_entry(t, previous);
                }
                if (previous != LITRYN_SYNTAX_NONE &&
                    litryn_syntax_record_at(t, previous)->as.node.depth == r->as.node.depth &&
                    litryn_syntax_checkpoint_at(t, previous) != NULL)
                {
                    return previous;
                }
            }
            return e;
        }
        e = litryn_syntax_parent_entry(t, e);
    }
    return LITRYN_SYNTAX_NONE;
}

/* A checkpointed island start converges only at its own level. When a
 * following sibling at an ancestor level depends on lookahead through the edit,
 * restart at that ancestor's level so its successor checkpoints are recomputed. */
static size_t island_start(const litryn_syntax_tree *t, size_t first, size_t end)
{
    const size_t start = island_start_local(t, first, end);
    if (start == LITRYN_SYNTAX_NONE)
    {
        return start;
    }
    size_t wide = LITRYN_SYNTAX_NONE;
    for (size_t a = litryn_syntax_parent_entry(t, start); a != LITRYN_SYNTAX_NONE;
         a = litryn_syntax_parent_entry(t, a))
    {
        if (litryn_syntax_checkpoint_at(t, a) != NULL && next_depends_through(t, a, first))
        {
            wide = a;
        }
    }
    return wide == LITRYN_SYNTAX_NONE ? start : island_start(t, entry_start(t, wide), end);
}

static void restore_checkpoint(parser *p, size_t position, litryn_syntax_checkpoint c)
{
    p->result = litryn_parser_cursor_seek(&p->cursor, position);
    if (p->result != LITRYN_OK)
    {
        return;
    }
    /* Preserve an unchanged preceding owner's attachment/placement dependency
     * on the first rebuilt child. The child's own lookahead replaces this state
     * after advancing, but its checkpoint must not lose the incoming proof. */
    p->lookahead_start = position - c.lookahead_dependency;
    p->lookahead_end = position;
    p->lookahead_exact = c.lookahead_boundary;
    p->cursor.line_start = position - c.column;
    p->cursor.indentation = c.indentation;
    p->cursor.line_prefix = c.line_prefix;
    p->cursor.code = c.code;
    p->cursor.row = c.row;
    p->cursor.previous = c.previous;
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

/* Patch only ancestors. Each summary and its local diagnostics occupy bounded
 * records; all intervening unchanged ranges are shared, not copied. */
static litryn_result splice_syntax(litryn_syntax_tree *out, const litryn_syntax_tree *old,
                                   const litryn_blocks *forest, size_t owner, size_t first,
                                   size_t end, size_t removed_children, size_t added_children,
                                   size_t old_start, size_t old_end, size_t new_end,
                                   size_t incoming_distance, bool *unsupported)
{
    litryn_vector ancestors = {0};
    size_t copied = 0;
    size_t before[LITRYN_BLOCK_METRICS];
    size_t after[LITRYN_BLOCK_METRICS];
    const litryn_syntax_record *wrapper = litryn_blocks_get(forest, 0);
    const size_t added_entries = forest->count - 1;
    const size_t added_nodes = wrapper->as.node.nodes - 1;
    const size_t removed_width = old_end - old_start;
    const size_t added_width = new_end - old_start;
    litryn_result result =
        litryn_vector_init(&ancestors, out->allocator, sizeof(size_t), _Alignof(size_t));
    litryn_blocks_prefix(&old->records, first, before);
    litryn_blocks_prefix(&old->records, end, after);
    for (size_t a = owner; a != LITRYN_SYNTAX_NONE && result == LITRYN_OK;
         a = litryn_syntax_parent_entry(old, a))
    {
        result = litryn_vector_append(&ancestors, &a, 1);
    }
    for (size_t i = ancestors.length; i != 0 && result == LITRYN_OK; --i)
    {
        const size_t a = ((size_t *)ancestors.data)[i - 1];
        const size_t start = entry_start(old, a);
        litryn_syntax_record r = *litryn_syntax_record_at(old, a);
        const size_t metadata = r.as.node.metadata;
        out->stats.reused_views += litryn_blocks_range_views(&old->records, copied, a - copied);
        result = litryn_blocks_share(&out->records, &old->records, copied, a - copied);
        if (result != LITRYN_OK)
        {
            break;
        }
        if (!resize_count(r.as.node.length, removed_width, added_width, &r.as.node.length) ||
            !resize_count(r.as.node.entries, end - first, added_entries, &r.as.node.entries) ||
            !resize_count(r.as.node.nodes, after[1] - before[1], added_nodes, &r.as.node.nodes) ||
            (a == owner && !resize_count(r.as.node.children, removed_children, added_children,
                                         &r.as.node.children)))
        {
            result = LITRYN_ERROR_OVERFLOW;
            break;
        }
        result = litryn_blocks_append(&out->records, &r);
        for (size_t j = 1; j <= metadata && result == LITRYN_OK; ++j)
        {
            r = *litryn_syntax_record_at(old, a + j);
            if (r.type == LITRYN_SYNTAX_RECORD_DIAGNOSTIC)
            {
                size_t from = start + r.as.diagnostic.offset;
                size_t to = from + r.as.diagnostic.length;
                /* A diagnostic endpoint inside the replaced forest cannot be
                 * inferred from a range delta; abandon this island safely. */
                if ((from > old_start && from < old_end) || (to > old_start && to < old_end))
                {
                    *unsupported = true;
                    result = LITRYN_ERROR_LIMIT;
                    break;
                }
                if (from >= old_end)
                {
                    from = new_end + (from - old_end);
                }
                if (to >= old_end)
                {
                    to = new_end + (to - old_end);
                }
                r.as.diagnostic.offset = from - start;
                r.as.diagnostic.length = to - from;
            }
            result = litryn_blocks_append(&out->records, &r);
        }
        copied = a + 1 + metadata;
    }
    if (result == LITRYN_OK)
    {
        out->stats.reused_views += litryn_blocks_range_views(&old->records, copied, first - copied);
        result = litryn_blocks_share(&out->records, &old->records, copied, first - copied);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_share(&out->records, forest, 1, added_entries);
    }
    if (result == LITRYN_OK && incoming_distance != 0)
    {
        /* Only the first suffix checkpoint changes. Its node, children and
         * byte span are unchanged. Keep both sides shared. */
        litryn_syntax_record record = *litryn_syntax_record_at(old, end + 1);
        record.as.checkpoint.lookahead_dependency = incoming_distance;
        out->stats.reused_views += litryn_blocks_range_views(&old->records, end, 1);
        result = litryn_blocks_share(&out->records, &old->records, end, 1);
        if (result == LITRYN_OK)
        {
            result = litryn_blocks_append(&out->records, &record);
        }
        end += 2;
    }
    if (result == LITRYN_OK)
    {
        out->stats.reused_views +=
            litryn_blocks_range_views(&old->records, end, old->records.count - end);
        result = litryn_blocks_share(&out->records, &old->records, end, old->records.count - end);
    }
    out->stats.reused_records = old->records.total[1] - (after[1] - before[1]) - ancestors.length;
    litryn_vector_destroy(&ancestors);
    return result;
}

/* Bounded proof lookup: one raw leaf, its direct root Paragraph/checkpoint, and
 * optional newline trivia. No Content-child selection or line preflight scan. */
static const litryn_syntax_record *neutral_record(const litryn_syntax_tree *tree, size_t entry,
                                                  litryn_syntax_neutral_work *work)
{
    ++work->proof_records; /* At most nine calls per attempt, including replacement copies. */
    return entry < tree->records.count
               ? litryn_blocks_get_counted(&tree->records, entry, &work->lookup)
               : NULL;
}

static litryn_result neutral_boundary(const litryn_source *source, size_t position,
                                      unsigned char *byte, litryn_syntax_neutral_work *work)
{
    ++work->boundary_bytes; /* A fixed, bounded window, including repeated reads. */
    return litryn_source_copy(source, litryn_source_revision(source), position, 1, byte);
}

static litryn_result try_neutral_update(litryn_syntax_tree *tree, const litryn_source *source,
                                        const litryn_token_stream *tokens,
                                        const litryn_text_transition *t,
                                        litryn_syntax_evidence *evidence,
                                        litryn_syntax_neutral_work *work)
{
    work->reason = LITRYN_SYNTAX_NEUTRAL_SHAPE;
    if (t->count != 1 || tree->root != 0 || tree->records.total[2] != 0)
    {
        return LITRYN_OK;
    }
    const litryn_text_change change = t->changes[0];
    const bool insertion = change.old_length == 0 && change.new_length != 0;
    const bool deletion = change.old_length != 0 && change.new_length == 0;
    if (!insertion && !deletion)
    {
        return LITRYN_OK;
    }
    const size_t raw_entry =
        litryn_blocks_find_counted(&tree->records, 0, change.old_start, &work->lookup);
    const litryn_syntax_record *raw = neutral_record(tree, raw_entry, work);
    if (raw == NULL || raw->type != LITRYN_SYNTAX_RECORD_NODE ||
        raw->as.node.kind != LITRYN_SYNTAX_RAW_CONTENT || raw->as.node.depth != 2 || raw_entry < 3)
    {
        return LITRYN_OK;
    }
    const size_t first = raw_entry - 2;
    const litryn_syntax_record *cp = neutral_record(tree, first + 1, work);
    work->reason = LITRYN_SYNTAX_NEUTRAL_NO_PROOF;
    if (cp == NULL || cp->type != LITRYN_SYNTAX_RECORD_CHECKPOINT ||
        !cp->as.checkpoint.neutral_raw || cp->as.checkpoint.lookahead_dependency != 0)
    {
        return LITRYN_OK;
    }
    if (successor_lookahead_crosses(tree, first, change.old_start))
    {
        return LITRYN_OK;
    }
    const litryn_syntax_checkpoint c = cp->as.checkpoint;
    const litryn_syntax_record *paragraph = neutral_record(tree, first, work);
    const litryn_syntax_record *root = neutral_record(tree, 0, work);
    const size_t tail = c.neutral_ending == 3 ? 2u : c.neutral_ending == 0 ? 0u : 1u;
    if (paragraph == NULL || root == NULL || c.neutral_ending > 3 || !c.root || c.depth != 1 ||
        c.frame_count != 0 || c.column != 0 || c.indentation != 0 || !c.line_prefix ||
        paragraph->type != LITRYN_SYNTAX_RECORD_NODE ||
        paragraph->as.node.kind != LITRYN_SYNTAX_PARAGRAPH || paragraph->as.node.depth != 1 ||
        paragraph->as.node.metadata != 1 || paragraph->as.node.flags != 0 ||
        paragraph->as.node.children != (tail == 0 ? 1u : 2u) ||
        paragraph->as.node.nodes != (tail == 0 ? 2u : 3u) ||
        paragraph->as.node.entries != (tail == 0 ? 3u : 4u) ||
        raw->as.node.length > SIZE_MAX - tail ||
        paragraph->as.node.length != raw->as.node.length + tail || raw->as.node.entries != 1 ||
        raw->as.node.nodes != 1 || raw->as.node.children != 0 || raw->as.node.metadata != 0 ||
        raw->as.node.flags != 0 || !raw->as.node.owns_bytes ||
        raw->as.node.last_child != (tail == 0) || root->type != LITRYN_SYNTAX_RECORD_NODE ||
        root->as.node.kind != LITRYN_SYNTAX_SOURCE || root->as.node.metadata != 0 ||
        root->as.node.length != t->old_length || first > tree->records.count ||
        paragraph->as.node.entries > tree->records.count - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix_counted(&tree->records, first, prefix, &work->lookup);
    const size_t old_start = prefix[0];
    const size_t raw_length = raw->as.node.length;
    if (old_start > t->old_length || paragraph->as.node.length > t->old_length - old_start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    work->reason = LITRYN_SYNTAX_NEUTRAL_ENDPOINT;
    if (change.old_start <= old_start || change.old_start - old_start >= raw_length)
    {
        return LITRYN_OK;
    }
    const size_t retained_prefix = change.old_start - old_start;
    if (deletion && change.old_length >= raw_length - retained_prefix)
    {
        return LITRYN_OK;
    }
    size_t new_raw_length;
    size_t new_paragraph_length;
    if (!resize_count(raw_length, change.old_length, change.new_length, &new_raw_length) ||
        !resize_count(paragraph->as.node.length, change.old_length, change.new_length,
                      &new_paragraph_length))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t old_end = old_start + paragraph->as.node.length;
    size_t new_end;
    size_t prefix_byte;
    size_t suffix_byte;
    /* Nonempty unchanged suffix includes the last raw byte and any terminator.
     * No zero-width mapping or inferred anchor affinity. */
    litryn_result result = litryn_text_transition_map_old(t, old_end - 1, 1, &new_end);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (new_end == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    ++new_end;
    /* Strict admission proved both surviving anchors and the removed endpoint
     * fit within the old raw range. Never map a zero-width ambiguous seam. */
    result = litryn_text_transition_map_old(t, change.old_start - 1, 1, &prefix_byte);
    if (result == LITRYN_OK)
    {
        result = litryn_text_transition_map_old(t, change.old_start + change.old_length, 1,
                                                &suffix_byte);
    }
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (prefix_byte != change.old_start - 1 ||
        suffix_byte != change.old_start + change.new_length || new_end < old_start ||
        new_end - old_start != new_paragraph_length || new_paragraph_length < tail ||
        new_paragraph_length - tail != new_raw_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (tail == 0 && (old_end != t->old_length || new_end != t->new_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (tail != 0)
    {
        const litryn_syntax_record *trivia = neutral_record(tree, raw_entry + 1, work);
        if (trivia == NULL || trivia->type != LITRYN_SYNTAX_RECORD_NODE ||
            trivia->as.node.kind != LITRYN_SYNTAX_TRIVIA || trivia->as.node.length != tail ||
            trivia->as.node.depth != 2 || trivia->as.node.entries != 1 ||
            trivia->as.node.nodes != 1 || trivia->as.node.children != 0 ||
            trivia->as.node.metadata != 0 || trivia->as.node.flags != 0 ||
            !trivia->as.node.owns_bytes || !trivia->as.node.last_child)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < tail; ++i)
        {
            unsigned char byte;
            result = neutral_boundary(source, new_end - tail + i, &byte, work);
            if (result != LITRYN_OK)
            {
                return result;
            }
            const unsigned char expected = c.neutral_ending == 1 || i == 1 ? '\n' : '\r';
            if (byte != expected)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    unsigned char first_byte = 0;
    const size_t boundaries[] = {old_start, prefix_byte, suffix_byte, new_end - tail - 1};
    for (size_t i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); ++i)
    {
        unsigned char byte;
        result = neutral_boundary(source, boundaries[i], &byte, work);
        if (result != LITRYN_OK)
        {
            return result;
        }
        if (i == 0)
        {
            first_byte = byte;
        }
        if (!neutral_byte(byte) || (i == 0 && horizontal(byte)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* Root BOM recognition precedes Paragraph parsing. Neutral high bytes can
     * concatenate into a new preamble, despite retaining the old first byte. */
    if (old_start == 0 && first_byte == 0xef && t->new_length >= 3)
    {
        unsigned char second;
        unsigned char third;
        result = neutral_boundary(source, 1, &second, work);
        if (result == LITRYN_OK)
        {
            result = neutral_boundary(source, 2, &third, work);
        }
        if (result != LITRYN_OK)
        {
            return result;
        }
        if (second == 0xbb && third == 0xbf)
        {
            work->reason = LITRYN_SYNTAX_NEUTRAL_PREFIX;
            return LITRYN_OK;
        }
    }
    work->reason = LITRYN_SYNTAX_NEUTRAL_PAYLOAD;
    if (insertion)
    {
        litryn_source_cursor cursor;
        result = litryn_source_cursor_seek(source, change.old_start, &cursor);
        if (result != LITRYN_OK)
        {
            return result;
        }
        size_t remaining = change.new_length;
        while (remaining != 0)
        {
            const unsigned char *bytes;
            size_t available;
            if (!litryn_source_cursor_span(&cursor, &bytes, &available) || available == 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t take = available < remaining ? available : remaining;
            for (size_t i = 0; i < take; ++i)
            {
                ++work->inserted_bytes; /* Bounded by this validated insertion length. */
                if (!neutral_byte(bytes[i]))
                {
                    return LITRYN_OK;
                }
            }
            litryn_source_cursor_advance(&cursor, take);
            remaining -= take;
        }
    }
    work->reason = LITRYN_SYNTAX_NEUTRAL_LEDGER;
    if (tokens->latest_update == NULL ||
        tokens->latest_update->old_publication != tree->token_publication)
    {
        return LITRYN_OK; /* Independently full-lexed current input remains supported. */
    }
    result = litryn_lexical_update_check(tokens->latest_update, tokens, &tree->ledger, t);
    if (result != LITRYN_OK)
    {
        return result;
    }

    litryn_syntax_tree staged = {0};
    litryn_syntax_tree forest = {0};
    result = litryn_syntax_storage_init(&staged, tree->allocator);
    if (result == LITRYN_OK)
    {
        result = litryn_syntax_storage_init(&forest, tree->allocator);
    }
    bool unsupported = false;
    const size_t end = first + paragraph->as.node.entries;
    if (result == LITRYN_OK)
    {
        litryn_blocks_test_fail_retain(&staged.records, tree->test_neutral_retain_failure);
        litryn_blocks_test_fail_retain(&staged.ledger, tree->test_ledger_retain_failure);
        litryn_syntax_record wrapper = *root;
        wrapper.as.node.length = new_end - old_start;
        wrapper.as.node.entries = 1 + paragraph->as.node.entries;
        wrapper.as.node.nodes = 1 + paragraph->as.node.nodes;
        wrapper.as.node.children = 1;
        result = litryn_blocks_append(&forest.records, &wrapper);
    }
    for (size_t i = first; result == LITRYN_OK && i < end; ++i)
    {
        litryn_syntax_record record = *neutral_record(tree, i, work);
        if (i == first)
        {
            record.as.node.length = new_paragraph_length;
        }
        else if (i == raw_entry)
        {
            record.as.node.length = new_raw_length;
        }
        result = litryn_blocks_append(&forest.records, &record);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_finish(&forest.records);
    }
    if (result == LITRYN_OK)
    {
        result = splice_syntax(&staged, tree, &forest.records, 0, first, end, 1, 1, old_start,
                               old_end, new_end, 0, &unsupported);
    }
    if (result == LITRYN_OK)
    {
        result =
            litryn_tokens_ledger(&staged.ledger, &tree->ledger, tree->token_publication, tokens, t);
    }
    if (result == LITRYN_OK)
    {
        if (evidence != NULL)
        {
            evidence->old_owner = evidence->new_owner = 0;
            evidence->region_count = 1;
            *litryn_syntax_evidence_regions(evidence) =
                (litryn_syntax_evidence_region){.old_first = first,
                                                .old_end = end,
                                                .new_first = first,
                                                .new_end = end,
                                                .old_start = old_start,
                                                .new_start = old_start,
                                                .old_length = old_end - old_start,
                                                .new_length = new_end - old_start,
                                                .change_first = 0,
                                                .change_count = 1};
            evidence->boundary_records = 4;
            evidence->record_views_published = litryn_blocks_view_count(&staged.records);
            evidence->ledger_views_published = litryn_blocks_view_count(&staged.ledger);
        }
        staged.root = 0;
        staged.source_length = t->new_length;
        staged.source_revision = t->new_revision;
        staged.publication = tree->publication + 1;
        staged.token_publication = tokens->publication;
        staged.stats.bytes = new_end - old_start; /* Logical replaced region, not reads. */
        staged.stats.records = paragraph->as.node.nodes;
        staged.stats.primary_publication = staged.records.work;
        staged.stats.secondary_publication = staged.ledger.work;
        const litryn_syntax_tree previous = *tree;
        *tree = staged;
        staged = previous;
        const litryn_blocks_work records_before = staged.records.work;
        const litryn_blocks_work ledger_before = staged.ledger.work;
        litryn_syntax_storage_destroy(&staged);
        tree->stats.primary_cleanup = litryn_blocks_work_delta(staged.records.work, records_before);
        tree->stats.secondary_cleanup = litryn_blocks_work_delta(staged.ledger.work, ledger_before);
        staged = (litryn_syntax_tree){0};
        work->reason = LITRYN_SYNTAX_NEUTRAL_LOCAL;
        work->local = true;
    }
    litryn_syntax_storage_destroy(&forest);
    litryn_syntax_storage_destroy(&staged);
    return result;
}

typedef struct incremental_change_bounds
{
    size_t old_start, old_end, new_start, new_end;
} incremental_change_bounds;

typedef struct incremental_island
{
    litryn_syntax_tree forest;
    size_t first, end;
    size_t old_start, old_end, new_start, new_end;
    size_t removed_children, added_children;
    size_t change_first, change_count;
} incremental_island;

static bool parser_add_size(size_t left, size_t right, size_t *out)
{
    return left <= SIZE_MAX - right && ((*out = left + right), true);
}

static size_t content_island_start(const litryn_syntax_tree *tree, size_t owner, size_t start,
                                   size_t end)
{
    size_t entry = island_start(tree, start, end);
    while (entry != LITRYN_SYNTAX_NONE)
    {
        const size_t parent = litryn_syntax_parent_entry(tree, entry);
        if (parent == owner)
        {
            return litryn_syntax_checkpoint_at(tree, entry) != NULL ? entry : LITRYN_SYNTAX_NONE;
        }
        if (parent == LITRYN_SYNTAX_NONE || litryn_syntax_record_at(tree, entry)->as.node.depth <=
                                                litryn_syntax_record_at(tree, owner)->as.node.depth)
        {
            break;
        }
        entry = parent;
    }
    if (start < tree->source_length)
    {
        entry = litryn_blocks_find(&tree->records, 0, start);
        while (entry != LITRYN_SYNTAX_NONE)
        {
            const size_t parent = litryn_syntax_parent_entry(tree, entry);
            if (parent == owner && litryn_syntax_checkpoint_at(tree, entry) != NULL)
            {
                return entry;
            }
            if (parent == LITRYN_SYNTAX_NONE ||
                litryn_syntax_record_at(tree, entry)->as.node.depth <=
                    litryn_syntax_record_at(tree, owner)->as.node.depth)
            {
                break;
            }
            entry = parent;
        }
    }
    if (start == end)
    {
        const litryn_syntax_record *content = litryn_syntax_record_at(tree, owner);
        if (content != NULL && content->type == LITRYN_SYNTAX_RECORD_NODE &&
            content->as.node.kind == LITRYN_SYNTAX_CONTENT && content->as.node.children == 2 &&
            content->as.node.entries > content->as.node.metadata + 1)
        {
            const size_t closer = owner + content->as.node.entries - 1;
            const litryn_syntax_record *record = litryn_syntax_record_at(tree, closer);
            if (record != NULL && record->type == LITRYN_SYNTAX_RECORD_NODE &&
                record->as.node.kind == LITRYN_SYNTAX_TOKEN &&
                litryn_syntax_parent_entry(tree, closer) == owner &&
                entry_start(tree, closer) == start)
            {
                return closer;
            }
        }
    }
    return LITRYN_SYNTAX_NONE;
}

static bool node_has_diagnostic(const litryn_syntax_tree *tree, size_t entry)
{
    const litryn_syntax_record *node = litryn_syntax_record_at(tree, entry);
    if (node == NULL || node->type != LITRYN_SYNTAX_RECORD_NODE)
    {
        return true;
    }
    for (size_t i = 1; i <= node->as.node.metadata; ++i)
    {
        const litryn_syntax_record *metadata = litryn_syntax_record_at(tree, entry + i);
        if (metadata == NULL || metadata->type == LITRYN_SYNTAX_RECORD_DIAGNOSTIC)
        {
            return true;
        }
    }
    return false;
}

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

/* Map an owner boundary with explicit before-edit affinity. The boundary starts
 * the region which owns an edit at that byte; no public anchor affinity is implied. */
static litryn_result map_old_owner_start(const incremental_change_bounds *bounds, size_t count,
                                         size_t position, size_t *out)
{
    /* The changes are ordered and disjoint: the last one starting before `position` is found by
     * halving, so each island maps its start in logarithmic time. */
    size_t before = 0;
    for (size_t span = count; span > 0;)
    {
        const size_t half = span / 2;
        if (bounds[before + half].old_start < position)
        {
            before += half + 1;
            span -= half + 1;
        }
        else
        {
            span = half;
        }
    }
    size_t old_cursor = 0;
    size_t new_cursor = 0;
    if (before > 0)
    {
        if (position < bounds[before - 1].old_end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        old_cursor = bounds[before - 1].old_end;
        new_cursor = bounds[before - 1].new_end;
    }
    if (position < old_cursor || position - old_cursor > SIZE_MAX - new_cursor)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *out = new_cursor + (position - old_cursor);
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

/* An empty delimited Content has no child checkpoint. Reconstruct the one
 * checkpoint needed at its interior from the unchanged standalone construct
 * prefix. This is bounded by the enclosing header, not by later body content. */
static litryn_result empty_content_checkpoint(const litryn_syntax_tree *tree,
                                              const litryn_source *source,
                                              const litryn_text_transition *transition,
                                              const incremental_change_bounds *bounds, size_t owner,
                                              size_t new_start, litryn_syntax_checkpoint *out)
{
    const size_t construct = litryn_syntax_parent_entry(tree, owner);
    const size_t wrapper = construct == LITRYN_SYNTAX_NONE
                               ? LITRYN_SYNTAX_NONE
                               : litryn_syntax_parent_entry(tree, construct);
    const size_t root = wrapper == LITRYN_SYNTAX_NONE ? LITRYN_SYNTAX_NONE
                                                      : litryn_syntax_parent_entry(tree, wrapper);
    const litryn_syntax_checkpoint *anchor =
        wrapper == LITRYN_SYNTAX_NONE ? NULL : litryn_syntax_checkpoint_at(tree, wrapper);
    parser p = {0};
    size_t old_anchor;
    size_t new_anchor;
    bool construct_start = false;
    content_flow flow = CONTENT_FLOW_CONTEXTUAL;
    if (out == NULL || construct == LITRYN_SYNTAX_NONE || wrapper == LITRYN_SYNTAX_NONE ||
        root != 0 || anchor == NULL ||
        litryn_syntax_record_at(tree, construct)->as.node.kind != LITRYN_SYNTAX_CONSTRUCT ||
        litryn_syntax_record_at(tree, wrapper)->as.node.kind !=
            LITRYN_SYNTAX_STANDALONE_CONSTRUCT ||
        new_start == 0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    old_anchor = entry_start(tree, wrapper);
    if (map_old_owner_start(bounds, transition->count, old_anchor, &new_anchor) != LITRYN_OK)
    {
        return LITRYN_ERROR_LIMIT;
    }
    p.result = litryn_parser_cursor_init(source, transition->new_revision, &p.cursor);
    if (p.result == LITRYN_OK)
    {
        restore_checkpoint(&p, new_anchor, *anchor);
    }
    p.construct_indent = anchor->construct_indent;
    while (p.result == LITRYN_OK && p.cursor.position < new_start)
    {
        if (!construct_start && peek(&p) == '\\' && letter(litryn_parser_peek(&p.cursor, 1)))
        {
            p.construct_indent = p.cursor.indentation;
            flow = command_body_flow(p.cursor);
            construct_start = true;
        }
        litryn_parser_advance(&p.cursor, 1);
    }
    if (p.result != LITRYN_OK)
    {
        return p.result;
    }
    if (!construct_start || p.cursor.previous != '{' || anchor->frame_count >= PARSER_DEPTH_LIMIT)
    {
        return LITRYN_ERROR_LIMIT;
    }
    p.depth = litryn_syntax_record_at(tree, owner)->as.node.depth;
    p.frame_count = anchor->frame_count + 1;
    p.closers[anchor->frame_count] = '}';
    *out = checkpoint(&p, false, new_start, flow);
    return LITRYN_OK;
}

static void incremental_island_destroy(incremental_island *island)
{
    litryn_syntax_storage_destroy(&island->forest);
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

/* Whether an island parsed from `first` that could converge at old entry `candidate`, having
 * consumed the changes before `included`, goes on instead: the next change's island would start
 * before `candidate` and the island holding both starts at `first` too. Reparsing it from `first`
 * would repeat this parse up to here, so it continues, and one island over many adjacent
 * paragraphs costs a parse of them once. */
static bool island_continues(const litryn_syntax_tree *tree, size_t owner,
                             const incremental_change_bounds *bounds, size_t count,
                             size_t first_change, size_t included, size_t first, size_t candidate)
{
    if (included >= count)
    {
        return false;
    }
    const size_t next =
        content_island_start(tree, owner, bounds[included].old_start, bounds[included].old_end);
    return next != LITRYN_SYNTAX_NONE && next < candidate &&
           content_island_start(tree, owner, bounds[first_change].old_start,
                                bounds[included].old_end) == first;
}

/* Parse one Content-child island against the final source. minimum_last prevents
 * convergence before a known overlapping change has been consumed. */
static litryn_result parse_content_island(const litryn_syntax_tree *tree,
                                          const litryn_source *source,
                                          const litryn_text_transition *transition,
                                          const incremental_change_bounds *bounds, size_t owner,
                                          size_t first_change, size_t minimum_last,
                                          incremental_island *out, bool *unsupported)
{
    litryn_syntax_builder builder;
    parser p = {0};
    size_t first;
    size_t candidate;
    size_t old_start;
    size_t old_end = 0;
    size_t new_start;
    size_t removed = 0;
    size_t included;
    size_t content_start;
    bool converged = false;
    litryn_result result;
    const size_t change_old_end = bounds[minimum_last].old_end;
    *unsupported = false;
    first = content_island_start(tree, owner, bounds[first_change].old_start, change_old_end);
    if (first == LITRYN_SYNTAX_NONE || node_has_diagnostic(tree, owner))
    {
        *unsupported = true;
        return LITRYN_ERROR_LIMIT;
    }
    old_start = entry_start(tree, first);
    result = map_old_owner_start(bounds, transition->count, old_start, &new_start);
    if (result != LITRYN_OK)
    {
        *unsupported = true;
        return LITRYN_ERROR_LIMIT;
    }
    *out = (incremental_island){.first = first,
                                .old_start = old_start,
                                .new_start = new_start,
                                .change_first = first_change};
    result = litryn_syntax_storage_init(&out->forest, tree->allocator);
    if (result != LITRYN_OK)
    {
        return result;
    }
    result = litryn_syntax_builder_init(&builder, tree->allocator);
    p.tree = &builder;
    p.result = result;
    if (p.result == LITRYN_OK)
    {
        p.result = litryn_parser_cursor_init(source, transition->new_revision, &p.cursor);
    }
    if (p.result == LITRYN_OK)
    {
        litryn_syntax_checkpoint checkpoint_value = {0};
        const litryn_syntax_checkpoint *stored = litryn_syntax_checkpoint_at(tree, first);
        if (stored != NULL)
        {
            checkpoint_value = *stored;
            /* The first rebuilt checkpoint can depend on a preceding unchanged
             * owner. Earlier edits move the two boundaries by different amounts;
             * preserve the dependency target, not its old relative distance. */
            if (checkpoint_value.lookahead_dependency != 0)
            {
                size_t target;
                if (checkpoint_value.lookahead_dependency > old_start ||
                    map_old_owner_start(bounds, transition->count,
                                        old_start - checkpoint_value.lookahead_dependency,
                                        &target) != LITRYN_OK ||
                    target > out->new_start)
                {
                    *unsupported = true;
                    p.result = LITRYN_ERROR_LIMIT;
                }
                else
                {
                    checkpoint_value.lookahead_dependency = out->new_start - target;
                }
            }
        }
        else
        {
            p.result = empty_content_checkpoint(tree, source, transition, bounds, owner,
                                                out->new_start, &checkpoint_value);
            if (p.result != LITRYN_OK)
            {
                *unsupported = p.result == LITRYN_ERROR_LIMIT;
            }
        }
        if (p.result == LITRYN_OK)
        {
            restore_checkpoint(&p, out->new_start, checkpoint_value);
        }
        builder.root = begin(&p, LITRYN_SYNTAX_SOURCE, out->new_start);
        content_start = checkpoint_value.content_start ? out->new_start : SIZE_MAX;
        included = minimum_last + 1;
        candidate = first;
        if (p.result == LITRYN_OK && !checkpoint_value.root && peek(&p) == '}' &&
            p.cursor.position >= bounds[included - 1].new_end &&
            map_new_after_changes(bounds, transition->count, included, p.cursor.position,
                                  &old_end) == LITRYN_OK)
        {
            while (candidate < tree->records.count && entry_start(tree, candidate) < old_end)
            {
                const litryn_syntax_record *record = litryn_syntax_record_at(tree, candidate);
                if (litryn_syntax_parent_entry(tree, candidate) != owner ||
                    litryn_syntax_checkpoint_at(tree, candidate) == NULL)
                {
                    break;
                }
                candidate += record->as.node.entries;
                ++removed;
            }
            converged =
                candidate < tree->records.count &&
                litryn_syntax_parent_entry(tree, candidate) == owner &&
                litryn_syntax_record_at(tree, candidate)->as.node.kind == LITRYN_SYNTAX_TOKEN &&
                entry_start(tree, candidate) == old_end;
        }
        while (!converged && peek(&p) >= 0 && (checkpoint_value.root || peek(&p) != '}'))
        {
            content_child(&p, builder.root, checkpoint_value.root, content_start,
                          (content_flow)checkpoint_value.flow, true);
            if (p.result != LITRYN_OK)
            {
                break;
            }
            while (included < transition->count && bounds[included].new_start < p.cursor.position)
            {
                ++included;
            }
            if (p.cursor.position < bounds[included - 1].new_end)
            {
                continue;
            }
            if (map_new_after_changes(bounds, transition->count, included, p.cursor.position,
                                      &old_end) != LITRYN_OK)
            {
                continue;
            }
            while (candidate < tree->records.count && entry_start(tree, candidate) < old_end)
            {
                const litryn_syntax_record *record = litryn_syntax_record_at(tree, candidate);
                if (litryn_syntax_parent_entry(tree, candidate) != owner ||
                    litryn_syntax_checkpoint_at(tree, candidate) == NULL)
                {
                    break;
                }
                candidate += record->as.node.entries;
                ++removed;
            }
            if (candidate < tree->records.count && entry_start(tree, candidate) == old_end)
            {
                const litryn_syntax_checkpoint *next = litryn_syntax_checkpoint_at(tree, candidate);
                if (next != NULL &&
                    checkpoint_equal(*next, checkpoint(&p, checkpoint_value.root, content_start,
                                                       (content_flow)checkpoint_value.flow)))
                {
                    if (!island_continues(tree, owner, bounds, transition->count, first_change,
                                          included, first, candidate))
                    {
                        converged = true;
                        break;
                    }
                    continue;
                }
            }
            if (checkpoint_value.root && candidate == tree->records.count &&
                p.cursor.position == transition->new_length && old_end == transition->old_length)
            {
                converged = true;
                break;
            }
            if (!checkpoint_value.root && peek(&p) == '}' && candidate < tree->records.count &&
                litryn_syntax_parent_entry(tree, candidate) == owner &&
                litryn_syntax_record_at(tree, candidate)->as.node.kind == LITRYN_SYNTAX_TOKEN &&
                entry_start(tree, candidate) == old_end &&
                !island_continues(tree, owner, bounds, transition->count, first_change, included,
                                  first, candidate))
            {
                converged = true;
                break;
            }
        }
        finish(&p, builder.root);
        if (p.result == LITRYN_OK && converged)
        {
            const size_t last_child = node(&p, builder.root)->last_child;
            if (last_child != LITRYN_SYNTAX_NONE && candidate < tree->records.count)
            {
                node(&p, last_child)->next_sibling = LITRYN_SYNTAX_NONE;
            }
            result = litryn_syntax_freeze(&out->forest.records, &builder, builder.root,
                                          litryn_syntax_record_at(tree, owner)->as.node.depth);
            if (result == LITRYN_OK)
            {
                result = adjust_forest_tail(
                    &out->forest, &builder, last_child,
                    candidate == owner + litryn_syntax_record_at(tree, owner)->as.node.entries);
            }
            if (result == LITRYN_OK)
            {
                out->end = candidate;
                out->old_end = old_end;
                out->new_end = p.cursor.position;
                out->removed_children = removed;
                out->added_children = node(&p, builder.root)->info.child_count;
                out->change_count = included - first_change;
            }
        }
        else
        {
            if (p.result == LITRYN_OK)
            {
                *unsupported = true;
            }
            result = p.result == LITRYN_OK ? LITRYN_ERROR_LIMIT : p.result;
        }
    }
    else
    {
        result = p.result;
    }
    litryn_syntax_builder_destroy(&builder);
    if (result != LITRYN_OK)
    {
        incremental_island_destroy(out);
    }
    return result;
}

static litryn_result publish_root_islands(litryn_syntax_tree *tree,
                                          const litryn_token_stream *tokens,
                                          const litryn_text_transition *transition,
                                          incremental_island *islands, size_t island_count,
                                          litryn_syntax_evidence *evidence, bool *unsupported)
{
    litryn_syntax_tree staged;
    litryn_syntax_record root = *litryn_syntax_record_at(tree, 0);
    litryn_blocks_work previous_records = {0};
    litryn_blocks_work previous_ledger = {0};
    size_t copied = 1 + root.as.node.metadata;
    size_t parsed_bytes = 0;
    size_t parsed_records = 0;
    size_t removed_nodes = 0;
    litryn_result result = litryn_syntax_storage_init(&staged, tree->allocator);
    if (result == LITRYN_OK)
    {
        litryn_blocks_test_fail_retain(&staged.ledger, tree->test_ledger_retain_failure);
    }
    bool published = false;
    if (result != LITRYN_OK)
    {
        litryn_syntax_storage_destroy(&staged);
        return result;
    }
    root.as.node.length = transition->new_length;
    for (size_t i = 0; i < island_count; ++i)
    {
        size_t before[LITRYN_BLOCK_METRICS];
        size_t after[LITRYN_BLOCK_METRICS];
        const size_t added_entries = islands[i].forest.records.count - 1;
        const size_t added_nodes = islands[i].forest.records.total[1] - 1;
        litryn_blocks_prefix(&tree->records, islands[i].first, before);
        litryn_blocks_prefix(&tree->records, islands[i].end, after);
        if (!resize_count(root.as.node.entries, islands[i].end - islands[i].first, added_entries,
                          &root.as.node.entries) ||
            !resize_count(root.as.node.nodes, after[1] - before[1], added_nodes,
                          &root.as.node.nodes) ||
            !resize_count(root.as.node.children, islands[i].removed_children,
                          islands[i].added_children, &root.as.node.children) ||
            !parser_add_size(parsed_bytes, islands[i].new_end - islands[i].new_start,
                             &parsed_bytes) ||
            !parser_add_size(parsed_records, added_nodes, &parsed_records) ||
            !parser_add_size(removed_nodes, after[1] - before[1], &removed_nodes))
        {
            result = LITRYN_ERROR_OVERFLOW;
            break;
        }
    }
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_append(&staged.records, &root);
    }
    if (result == LITRYN_OK && root.as.node.metadata != 0)
    {
        *unsupported = true;
        result = LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; result == LITRYN_OK && i < island_count; ++i)
    {
        litryn_syntax_evidence_region *region =
            evidence == NULL ? NULL : &litryn_syntax_evidence_regions(evidence)[i];
        staged.stats.reused_views +=
            litryn_blocks_range_views(&tree->records, copied, islands[i].first - copied);
        result =
            litryn_blocks_share(&staged.records, &tree->records, copied, islands[i].first - copied);
        if (result == LITRYN_OK && region != NULL)
        {
            region->old_first = islands[i].first;
            region->old_end = islands[i].end;
            region->new_first = staged.records.count;
            region->old_start = islands[i].old_start;
            region->old_length = islands[i].old_end - islands[i].old_start;
            region->new_start = islands[i].new_start;
            region->new_length = islands[i].new_end - islands[i].new_start;
            region->change_first = islands[i].change_first;
            region->change_count = islands[i].change_count;
        }
        if (result == LITRYN_OK)
        {
            result = litryn_blocks_share(&staged.records, &islands[i].forest.records, 1,
                                         islands[i].forest.records.count - 1);
        }
        if (result == LITRYN_OK && region != NULL)
        {
            region->new_end = staged.records.count;
        }
        copied = islands[i].end;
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
    if (result == LITRYN_OK && evidence != NULL && island_count > SIZE_MAX / 4)
    {
        result = LITRYN_ERROR_OVERFLOW;
    }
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
        staged.stats.bytes = parsed_bytes;
        staged.stats.records = parsed_records;
        staged.stats.reused_records = tree->records.total[1] >= removed_nodes
                                          ? tree->records.total[1] - removed_nodes - 1
                                          : 0;
        staged.stats.primary_publication = staged.records.work;
        staged.stats.secondary_publication = staged.ledger.work;
        if (evidence != NULL)
        {
            evidence->old_owner = 0;
            evidence->new_owner = 0;
            evidence->region_count = island_count;
            evidence->boundary_records += island_count * 4;
            evidence->root_issues = false;
            evidence->record_views_published = litryn_blocks_view_count(&staged.records);
            evidence->ledger_views_published = litryn_blocks_view_count(&staged.ledger);
        }
        *tree = staged;
        staged = previous;
        published = true;
    }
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

/* Compose several direct-child replacements below one Content owner. Only the
 * bounded ancestor path is copied; unchanged record gaps remain shared. */
static litryn_result publish_content_islands(litryn_syntax_tree *tree,
                                             const litryn_token_stream *tokens,
                                             const litryn_text_transition *transition, size_t owner,
                                             incremental_island *islands, size_t island_count,
                                             litryn_syntax_evidence *evidence, bool *unsupported)
{
    litryn_syntax_tree staged;
    litryn_vector ancestors = {0};
    litryn_blocks_work previous_records = {0};
    litryn_blocks_work previous_ledger = {0};
    size_t copied = 0;
    size_t parsed_bytes = 0;
    size_t parsed_records = 0;
    size_t removed_nodes = 0;
    size_t removed_entries = 0;
    size_t added_entries = 0;
    size_t removed_children = 0;
    size_t added_children = 0;
    size_t removed_bytes = 0;
    size_t added_bytes = 0;
    litryn_result result = litryn_syntax_storage_init(&staged, tree->allocator);
    bool published = false;
    (void)unsupported;
    if (result == LITRYN_OK)
    {
        litryn_blocks_test_fail_retain(&staged.ledger, tree->test_ledger_retain_failure);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_vector_init(&ancestors, tree->allocator, sizeof(size_t), _Alignof(size_t));
    }
    for (size_t a = owner; result == LITRYN_OK && a != LITRYN_SYNTAX_NONE;
         a = litryn_syntax_parent_entry(tree, a))
    {
        result = litryn_vector_append(&ancestors, &a, 1);
    }
    for (size_t i = 0; result == LITRYN_OK && i < island_count; ++i)
    {
        size_t before[LITRYN_BLOCK_METRICS];
        size_t after[LITRYN_BLOCK_METRICS];
        const size_t forest_entries = islands[i].forest.records.count - 1;
        const size_t forest_nodes = islands[i].forest.records.total[1] - 1;
        litryn_blocks_prefix(&tree->records, islands[i].first, before);
        litryn_blocks_prefix(&tree->records, islands[i].end, after);
        if (!parser_add_size(removed_entries, islands[i].end - islands[i].first,
                             &removed_entries) ||
            !parser_add_size(added_entries, forest_entries, &added_entries) ||
            !parser_add_size(removed_nodes, after[1] - before[1], &removed_nodes) ||
            !parser_add_size(parsed_records, forest_nodes, &parsed_records) ||
            !parser_add_size(parsed_bytes, islands[i].new_end - islands[i].new_start,
                             &parsed_bytes) ||
            !parser_add_size(removed_children, islands[i].removed_children, &removed_children) ||
            !parser_add_size(added_children, islands[i].added_children, &added_children))
        {
            result = LITRYN_ERROR_OVERFLOW;
        }
    }
    for (size_t i = 0; result == LITRYN_OK && i < transition->count; ++i)
    {
        if (!parser_add_size(removed_bytes, transition->changes[i].old_length, &removed_bytes) ||
            !parser_add_size(added_bytes, transition->changes[i].new_length, &added_bytes))
        {
            result = LITRYN_ERROR_OVERFLOW;
        }
    }
    for (size_t i = ancestors.length; result == LITRYN_OK && i != 0; --i)
    {
        const size_t entry = ((const size_t *)ancestors.data)[i - 1];
        litryn_syntax_record record = *litryn_syntax_record_at(tree, entry);
        staged.stats.reused_views +=
            litryn_blocks_range_views(&tree->records, copied, entry - copied);
        result = litryn_blocks_share(&staged.records, &tree->records, copied, entry - copied);
        if (result == LITRYN_OK &&
            (!resize_count(record.as.node.length, removed_bytes, added_bytes,
                           &record.as.node.length) ||
             !resize_count(record.as.node.entries, removed_entries, added_entries,
                           &record.as.node.entries) ||
             !resize_count(record.as.node.nodes, removed_nodes, parsed_records,
                           &record.as.node.nodes) ||
             (entry == owner && !resize_count(record.as.node.children, removed_children,
                                              added_children, &record.as.node.children))))
        {
            result = LITRYN_ERROR_OVERFLOW;
        }
        if (result == LITRYN_OK)
        {
            result = litryn_blocks_append(&staged.records, &record);
        }
        copied = entry + 1;
    }
    for (size_t i = 0; result == LITRYN_OK && i < island_count; ++i)
    {
        litryn_syntax_evidence_region *region =
            evidence == NULL ? NULL : &litryn_syntax_evidence_regions(evidence)[i];
        staged.stats.reused_views +=
            litryn_blocks_range_views(&tree->records, copied, islands[i].first - copied);
        result =
            litryn_blocks_share(&staged.records, &tree->records, copied, islands[i].first - copied);
        if (result == LITRYN_OK && region != NULL)
        {
            region->old_first = islands[i].first;
            region->old_end = islands[i].end;
            region->new_first = staged.records.count;
            region->old_start = islands[i].old_start;
            region->old_length = islands[i].old_end - islands[i].old_start;
            region->new_start = islands[i].new_start;
            region->new_length = islands[i].new_end - islands[i].new_start;
            region->change_first = islands[i].change_first;
            region->change_count = islands[i].change_count;
        }
        if (result == LITRYN_OK)
        {
            result = litryn_blocks_share(&staged.records, &islands[i].forest.records, 1,
                                         islands[i].forest.records.count - 1);
        }
        if (result == LITRYN_OK && region != NULL)
        {
            region->new_end = staged.records.count;
        }
        copied = islands[i].end;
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
        staged.stats.bytes = parsed_bytes;
        staged.stats.records = parsed_records;
        staged.stats.reused_records =
            tree->records.total[1] >= removed_nodes
                ? tree->records.total[1] - removed_nodes - ancestors.length
                : 0;
        staged.stats.primary_publication = staged.records.work;
        staged.stats.secondary_publication = staged.ledger.work;
        if (evidence != NULL)
        {
            evidence->old_owner = owner;
            evidence->new_owner = owner;
            evidence->region_count = island_count;
            evidence->boundary_records += ancestors.length + island_count * 4;
            evidence->root_issues = false;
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

static litryn_result update_syntax_multi(litryn_syntax_tree *tree, const litryn_source *source,
                                         const litryn_token_stream *tokens,
                                         const litryn_text_transition *transition, size_t owner,
                                         litryn_syntax_evidence *evidence, bool *unsupported)
{
    litryn_vector bounds_vector = {0};
    litryn_vector islands_vector = {0};
    litryn_result result =
        litryn_vector_init(&bounds_vector, tree->allocator, sizeof(incremental_change_bounds),
                           _Alignof(incremental_change_bounds));
    *unsupported = false;
    for (size_t i = 0; result == LITRYN_OK && i < transition->count; ++i)
    {
        const incremental_change_bounds empty = {0};
        result = litryn_vector_append(&bounds_vector, &empty, 1);
    }
    if (result == LITRYN_OK)
    {
        result = change_bounds(transition, (incremental_change_bounds *)bounds_vector.data);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_vector_init(&islands_vector, tree->allocator, sizeof(incremental_island),
                                    _Alignof(incremental_island));
    }
    size_t change = 0;
    size_t reparsed = 0;
    while (result == LITRYN_OK && change < transition->count)
    {
        incremental_island island = {0};
        size_t minimum_last = change;
        for (;;)
        {
            bool island_unsupported = false;
            result = parse_content_island(tree, source, transition,
                                          (incremental_change_bounds *)bounds_vector.data, owner,
                                          change, minimum_last, &island, &island_unsupported);
            if (island_unsupported)
            {
                *unsupported = true;
            }
            if (result != LITRYN_OK)
            {
                break;
            }
            const size_t next_change = island.change_first + island.change_count;
            if (next_change >= transition->count)
            {
                break;
            }
            const incremental_change_bounds *bounds = bounds_vector.data;
            const size_t next_first = content_island_start(
                tree, owner, bounds[next_change].old_start, bounds[next_change].old_end);
            if (next_first == LITRYN_SYNTAX_NONE || next_first >= island.end)
            {
                break;
            }
            reparsed += island.new_end - island.new_start;
            incremental_island_destroy(&island);
            minimum_last = next_change;
        }
        if (result == LITRYN_OK)
        {
            change = island.change_first + island.change_count;
            result = litryn_vector_append(&islands_vector, &island, 1);
            if (result != LITRYN_OK)
            {
                incremental_island_destroy(&island);
            }
        }
    }
    if (result == LITRYN_OK)
    {
        result = owner == 0 ? publish_root_islands(tree, tokens, transition,
                                                   (incremental_island *)islands_vector.data,
                                                   islands_vector.length, evidence, unsupported)
                            : publish_content_islands(tree, tokens, transition, owner,
                                                      (incremental_island *)islands_vector.data,
                                                      islands_vector.length, evidence, unsupported);
    }
    if (result == LITRYN_OK)
    {
        tree->stats.reparsed_bytes = reparsed;
    }
    for (size_t i = 0; i < islands_vector.length; ++i)
    {
        incremental_island_destroy(&((incremental_island *)islands_vector.data)[i]);
    }
    litryn_vector_destroy(&islands_vector);
    litryn_vector_destroy(&bounds_vector);
    return result;
}

static bool can_update_content_islands(const litryn_syntax_tree *tree,
                                       const litryn_text_transition *transition, size_t *out_owner)
{
    size_t owner = LITRYN_SYNTAX_NONE;
    for (size_t i = 0; i < transition->count; ++i)
    {
        const litryn_text_change change = transition->changes[i];
        size_t entry = LITRYN_SYNTAX_NONE;
        if (change.old_length == 0 && change.old_start < tree->source_length)
        {
            size_t candidate = litryn_blocks_find(&tree->records, 0, change.old_start);
            while (candidate != LITRYN_SYNTAX_NONE)
            {
                const litryn_syntax_record *record = litryn_syntax_record_at(tree, candidate);
                if (record->type == LITRYN_SYNTAX_RECORD_NODE &&
                    record->as.node.kind == LITRYN_SYNTAX_CONTENT && record->as.node.children == 2)
                {
                    entry = candidate + record->as.node.entries - 1;
                    break;
                }
                candidate = litryn_syntax_parent_entry(tree, candidate);
            }
        }
        if (entry == LITRYN_SYNTAX_NONE && change.old_start < tree->source_length)
        {
            size_t candidate = litryn_blocks_find(&tree->records, 0, change.old_start);
            while (candidate != LITRYN_SYNTAX_NONE)
            {
                const size_t candidate_parent = litryn_syntax_parent_entry(tree, candidate);
                if (litryn_syntax_checkpoint_at(tree, candidate) != NULL &&
                    candidate_parent != LITRYN_SYNTAX_NONE &&
                    (litryn_syntax_record_at(tree, candidate_parent)->as.node.kind ==
                         LITRYN_SYNTAX_SOURCE ||
                     litryn_syntax_record_at(tree, candidate_parent)->as.node.kind ==
                         LITRYN_SYNTAX_CONTENT))
                {
                    entry = candidate;
                    break;
                }
                candidate = candidate_parent;
            }
        }
        if (entry == LITRYN_SYNTAX_NONE)
        {
            entry = island_start(tree, change.old_start, change.old_start + change.old_length);
        }
        const size_t parent = entry == LITRYN_SYNTAX_NONE ? LITRYN_SYNTAX_NONE
                                                          : litryn_syntax_parent_entry(tree, entry);
        if (parent == LITRYN_SYNTAX_NONE ||
            (litryn_syntax_record_at(tree, parent)->as.node.kind != LITRYN_SYNTAX_SOURCE &&
             litryn_syntax_record_at(tree, parent)->as.node.kind != LITRYN_SYNTAX_CONTENT) ||
            (owner != LITRYN_SYNTAX_NONE && owner != parent))
        {
            return false;
        }
        owner = parent;
    }
    if (owner != 0)
    {
        for (size_t entry = owner; entry != LITRYN_SYNTAX_NONE;
             entry = litryn_syntax_parent_entry(tree, entry))
        {
            if (node_has_diagnostic(tree, entry))
            {
                return false;
            }
        }
    }
    if (owner != 0 && successor_lookahead_crosses(tree, owner, transition->changes[0].old_start))
    {
        return false;
    }
    *out_owner = owner;
    return true;
}

/* Choose a wider canonical parse, rather than relabelling nested evidence.
 * Restart a complete standalone Paragraph for a single interior transaction
 * or an insertion immediately after its closer. Growing replacements and
 * after-closer insertions require the bounded two-Paragraph result above;
 * other interior edits may retain the existing one-to-one replacement.
 * No old header/delimiter byte is removed. Canonical grammar and checkpoint
 * convergence still certify the result, including any trailing blank line. */

static litryn_result update_syntax_conservative(litryn_syntax_tree *tree,
                                                const litryn_source *source,
                                                const litryn_token_stream *tokens,
                                                const litryn_text_transition *t,
                                                litryn_syntax_evidence *evidence)
{
    litryn_result result = litryn_text_transition_validate(t);
    litryn_syntax_tree staged;
    litryn_syntax_tree forest;
    litryn_syntax_builder builder;
    parser p = {0};
    litryn_blocks_work previous_records = {0};
    litryn_blocks_work previous_ledger = {0};
    size_t first;
    size_t owner;
    size_t candidate;
    size_t old_start;
    size_t old_end = 0;
    size_t removed = 0;
    size_t parent_end;
    size_t last_old_end;
    size_t last_new_end;
    size_t content_start;
    size_t incoming_distance = 0;
    bool converged = false;
    bool unsupported = false;
    bool published = false;
    litryn_syntax_checkpoint c;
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
    result = validate_input(source, tokens, t->new_revision);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (tree->source_revision != t->old_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (tree->source_length != t->old_length || litryn_source_length(source) != t->new_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t island_owner = LITRYN_SYNTAX_NONE;
    const bool islands = can_update_content_islands(tree, t, &island_owner);
    if (islands && (t->count > 1 || island_owner != 0))
    {
        result = update_syntax_multi(tree, source, tokens, t, island_owner, evidence, &unsupported);
        if (result != LITRYN_ERROR_LIMIT || !unsupported)
        {
            return result;
        }
        /* A nested or recovery-connected batch can still use the established
         * one-envelope incremental parser before requiring a full parse. */
        if (evidence != NULL)
        {
            evidence->region_count = 0;
        }
        unsupported = false;
    }
    {
        const litryn_text_change last = t->changes[t->count - 1];
        last_old_end = last.old_start + last.old_length;
        last_new_end = t->new_length - (t->old_length - last_old_end);
    }
    first = island_start(tree, t->changes[0].old_start, last_old_end);
    if (first == LITRYN_SYNTAX_NONE)
    {
        goto fallback;
    }
    c = *litryn_syntax_checkpoint_at(tree, first);
    owner = litryn_syntax_parent_entry(tree, first);
    parent_end = owner + litryn_syntax_record_at(tree, owner)->as.node.entries;
    old_start = entry_start(tree, first);
    candidate = first;
    result = litryn_syntax_storage_init(&staged, tree->allocator);
    if (result == LITRYN_OK)
    {
        litryn_blocks_test_fail_retain(&staged.ledger, tree->test_ledger_retain_failure);
    }
    if (result != LITRYN_OK)
    {
        litryn_syntax_storage_destroy(&staged);
        return result;
    }
    result = litryn_syntax_storage_init(&forest, tree->allocator);
    if (result != LITRYN_OK)
    {
        litryn_syntax_storage_destroy(&forest);
        litryn_syntax_storage_destroy(&staged);
        return result;
    }
    result = litryn_syntax_builder_init(&builder, tree->allocator);
    p.tree = &builder;
    p.result = result;
    if (p.result == LITRYN_OK)
    {
        p.result = litryn_parser_cursor_init(source, t->new_revision, &p.cursor);
    }
    if (p.result == LITRYN_OK)
    {
        restore_checkpoint(&p, old_start, c);
        builder.root = begin(&p, LITRYN_SYNTAX_SOURCE, old_start);
        content_start = c.content_start ? old_start : SIZE_MAX;
        if (c.root && c.content_start && old_start == 0 &&
            litryn_parser_matches(p.cursor, "\xef\xbb\xbf"))
        {
            leaf(&p, builder.root, LITRYN_SYNTAX_TRIVIA, 3);
            p.cursor.line_start = p.cursor.position;
            p.cursor.line_prefix = true;
            content_start = p.cursor.position;
        }
        while (peek(&p) >= 0 && (c.root || peek(&p) != '}'))
        {
            content_child(&p, builder.root, c.root, content_start, (content_flow)c.flow, true);
            if (p.result != LITRYN_OK)
            {
                break;
            }
            if (p.cursor.position < last_new_end)
            {
                continue;
            }
            old_end = last_old_end + (p.cursor.position - last_new_end);
            while (candidate < parent_end && entry_start(tree, candidate) < old_end)
            {
                const litryn_syntax_record *r = litryn_syntax_record_at(tree, candidate);
                if (litryn_syntax_checkpoint_at(tree, candidate) == NULL)
                {
                    break;
                }
                candidate += r->as.node.entries;
                ++removed;
            }
            if (candidate < parent_end && entry_start(tree, candidate) == old_end)
            {
                const litryn_syntax_checkpoint *next = litryn_syntax_checkpoint_at(tree, candidate);
                if (next != NULL)
                {
                    litryn_syntax_checkpoint current =
                        checkpoint(&p, c.root, content_start, (content_flow)c.flow);
                    const size_t distance = current.lookahead_dependency;
                    /* A changed line can move the following command. If both
                     * probes stop on its initial backslash, no later checkpoint
                     * can depend on either probe. Rebind this one only. */
                    if (c.root && current.column == 0 && current.lookahead_boundary &&
                        next->lookahead_boundary && peek(&p) == '\\')
                    {
                        current.lookahead_dependency = next->lookahead_dependency;
                    }
                    if (checkpoint_equal(*next, current))
                    {
                        if (distance != next->lookahead_dependency)
                        {
                            incoming_distance = distance;
                        }
                        converged = true;
                        break;
                    }
                }
            }
            /* EOF is a safe root-shell boundary, but an unterminated nested
             * Content body requires its owning construct to be recomputed. */
            if (c.root && candidate == parent_end && p.cursor.position == t->new_length &&
                old_end == t->old_length)
            {
                converged = true;
                break;
            }
        }
        finish(&p, builder.root);
    }
    result = p.result;
    if (result == LITRYN_OK && converged)
    {
        /* Last child status belongs to the existing Content owner, not the
         * temporary forest wrapper. Preserve its following sibling relation. */
        const size_t last_child = node(&p, builder.root)->last_child;
        if (last_child != LITRYN_SYNTAX_NONE && candidate < parent_end)
        {
            node(&p, last_child)->next_sibling = LITRYN_SYNTAX_NONE;
        }
        result = litryn_syntax_freeze(&forest.records, &builder, builder.root,
                                      litryn_syntax_record_at(tree, owner)->as.node.depth);
        if (result == LITRYN_OK)
        {
            /* Freeze the forest with a non-last final child when a suffix exists.
             * Copy that one record using a second small staged block sequence. */
            litryn_blocks adjusted;
            result = litryn_blocks_init(&adjusted, tree->allocator, forest.records.entry_size,
                                        forest.records.measure);
            if (result == LITRYN_OK)
            {
                const size_t last_entry =
                    ((const litryn_syntax_node_record *)litryn_syntax_table_at(&builder.nodes,
                                                                               last_child))
                        ->serial;
                litryn_syntax_record r =
                    *(const litryn_syntax_record *)litryn_blocks_get(&forest.records, last_entry);
                r.as.node.last_child = candidate == parent_end;
                result = litryn_blocks_share(&adjusted, &forest.records, 0, last_entry);
                if (result == LITRYN_OK)
                {
                    result = litryn_blocks_append(&adjusted, &r);
                }
                if (result == LITRYN_OK)
                {
                    result = litryn_blocks_share(&adjusted, &forest.records, last_entry + 1,
                                                 forest.records.count - last_entry - 1);
                }
                if (result == LITRYN_OK)
                {
                    const litryn_blocks previous = forest.records;
                    forest.records = adjusted;
                    adjusted = previous;
                }
            }
            litryn_blocks_destroy(&adjusted);
        }
        if (result == LITRYN_OK)
        {
            result = splice_syntax(&staged, tree, &forest.records, owner, first, candidate, removed,
                                   node(&p, builder.root)->info.child_count, old_start, old_end,
                                   p.cursor.position, incoming_distance, &unsupported);
        }
        if (result == LITRYN_OK)
        {
            result = litryn_tokens_ledger(&staged.ledger, &tree->ledger, tree->token_publication,
                                          tokens, t);
        }
        if (result == LITRYN_OK)
        {
            const litryn_syntax_tree previous = *tree;
            previous_records = previous.records.work;
            previous_ledger = previous.ledger.work;
            if (evidence != NULL)
            {
                litryn_syntax_evidence_region *region = litryn_syntax_evidence_regions(evidence);
                evidence->old_owner = owner;
                evidence->new_owner = owner;
                evidence->region_count = 1;
                region->old_first = first;
                region->old_end = candidate;
                region->new_first = first;
                region->new_end = first + forest.records.count - 1;
                region->old_start = old_start;
                region->new_start = old_start;
                region->old_length = old_end - old_start;
                region->new_length = p.cursor.position - old_start;
                region->change_first = 0;
                region->change_count = t->count;
                evidence->boundary_records += 4u + (incoming_distance != 0);
                evidence->root_issues = litryn_syntax_record_at(tree, 0)->as.node.metadata != 0;
                evidence->record_views_published = litryn_blocks_view_count(&staged.records);
                evidence->ledger_views_published = litryn_blocks_view_count(&staged.ledger);
            }
            staged.publication = tree->publication + 1;
            staged.token_publication = tokens->publication;
            staged.source_revision = t->new_revision;
            staged.source_length = t->new_length;
            staged.root = 0;
            staged.stats = (litryn_incremental_stats){.bytes = p.cursor.position - old_start,
                                                      .records = forest.records.total[1] - 1,
                                                      .reused_records = staged.stats.reused_records,
                                                      .reused_views = staged.stats.reused_views};
            staged.stats.primary_publication = staged.records.work;
            staged.stats.secondary_publication = staged.ledger.work;
            *tree = staged;
            staged = previous;
            published = true;
        }
    }
    litryn_syntax_builder_destroy(&builder);
    litryn_syntax_storage_destroy(&staged);
    litryn_syntax_storage_destroy(&forest);
    if (published)
    {
        tree->stats.primary_cleanup =
            litryn_blocks_work_delta(staged.records.work, previous_records);
        tree->stats.secondary_cleanup =
            litryn_blocks_work_delta(staged.ledger.work, previous_ledger);
    }
    if ((result == LITRYN_ERROR_LIMIT && unsupported) || (result == LITRYN_OK && !converged))
    {
        goto fallback;
    }
    return result;
fallback:
    if (evidence != NULL)
    {
        evidence->full_fallback = true;
        evidence->region_count = 0;
    }
    result = litryn_syntax_tree_parse(tree, source, tokens, t->new_revision);
    if (result == LITRYN_OK)
    {
        tree->stats.full_fallback = true;
        tree->stats.escalations = 1;
        if (evidence != NULL)
        {
            evidence->record_views_published = litryn_blocks_view_count(&tree->records);
            evidence->ledger_views_published = litryn_blocks_view_count(&tree->ledger);
        }
    }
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
    const bool disabled = tree->test_disable_neutral;
    litryn_syntax_neutral_work work = {.reason = LITRYN_SYNTAX_NEUTRAL_FORCED};
    if (!disabled)
    {
        result = try_neutral_update(tree, source, tokens, transition, evidence, &work);
    }
    if (result == LITRYN_OK && !work.local)
    {
        result = update_syntax_conservative(tree, source, tokens, transition, evidence);
    }
    if (result == LITRYN_OK)
    {
        tree->neutral_work = work;
        tree->test_disable_neutral = disabled;
    }
    return result;
}

litryn_result litryn_syntax_tree_update(litryn_syntax_tree *tree, const litryn_source *source,
                                        const litryn_token_stream *tokens,
                                        const litryn_text_transition *transition)
{
    return litryn_syntax_update_staged(tree, source, tokens, transition, NULL);
}
