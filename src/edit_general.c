#include "edit_general.h"

#include "litryn/authored.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/vector.h"

#include <string.h>

enum
{
    GENERAL_DEPTH = 64, /* Scopes nested deeper than this are not rewritten. */
    GENERAL_NAME = 16,  /* A command name read to classify it; longer names are blocks. */
};

/* How a scope's body takes part in a rewrite. INLINE closes after the kept start and opens again
 * before the kept end; BLOCK is a paragraph's kind (or holds paragraphs); LITERAL is \\verb's
 * literal body, closed and opened again as INLINE is; VERBATIM, TABLE, ROW and CELL are left to
 * their own edits. */
typedef enum scope_kind
{
    SCOPE_INLINE,
    SCOPE_LITERAL,
    SCOPE_BLOCK,
    SCOPE_VERBATIM,
    SCOPE_TABLE,
    SCOPE_ROW,
    SCOPE_CELL
} scope_kind;

/* A command or wrapper whose body holds a position: its header [start, open_end), its body
 * [open_end, close_start) and its closer [close_start, end). `body` is the node whose children
 * are the body's. */
typedef struct scope
{
    size_t node, body;
    size_t start, open_end, close_start, end;
    scope_kind kind;
    bool single;  /* A heading: Enter splits it in two. */
    bool caption; /* A figure's caption, which holds one paragraph. */
    bool item;    /* A list's item: Enter makes its rest the next item. */
    bool emptied; /* A heading, `\block` or `\quote`: all its text deleted, it goes. */
    bool note;    /* A footnote's or endnote's text, a story of its own. */
} scope;

typedef struct scope_path
{
    scope at[GENERAL_DEPTH];
    size_t depth;
    bool overflow;
} scope_path;

typedef struct general_context
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_u64 revision;
    const litryn_syntax_tree *syntax;
    size_t length;
} general_context;

struct litryn_general_edit
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_u64 revision;
    litryn_vector edits;   /* litryn_source_edit, insert pointing into `bytes` */
    litryn_vector offsets; /* size_t: each edit's insert offset in `bytes` */
    litryn_vector bytes;
    litryn_authored_edit_post_selection post;
    /* The check's region and the headers of the scopes holding it, outermost first. */
    size_t region_start, region_end;
    size_t headers[GENERAL_DEPTH][2];
    size_t header_count;
    /* The kept comments' bytes in `bytes`, written at a line's start by design. */
    size_t comment_start, comment_end;
};

static litryn_result node(const general_context *c, size_t id, litryn_syntax_node_info *out)
{
    return litryn_syntax_tree_node(c->syntax, id, out);
}

static size_t first_child(const general_context *c, size_t id)
{
    size_t child = LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_first_child(c->syntax, id, &child) == LITRYN_OK ? child
                                                                              : LITRYN_SYNTAX_NONE;
}

static size_t next_sibling(const general_context *c, size_t id)
{
    size_t next = LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_next_sibling(c->syntax, id, &next) == LITRYN_OK ? next
                                                                              : LITRYN_SYNTAX_NONE;
}

static size_t last_child(const general_context *c, size_t id)
{
    size_t last = LITRYN_SYNTAX_NONE;
    for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        last = child;
    }
    return last;
}

static bool byte_at(const general_context *c, size_t at, unsigned char *out)
{
    return at < c->length && litryn_source_copy(c->source, c->revision, at, 1, out) == LITRYN_OK;
}

static bool blank(unsigned char b)
{
    return b == ' ' || b == '\t' || b == '\n' || b == '\r';
}

static bool name_is(const char *name, size_t length, const char *const *names, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (strlen(names[i]) == length && !memcmp(names[i], name, length))
        {
            return true;
        }
    }
    return false;
}

/* The name of a command node, up to GENERAL_NAME bytes; 0 for none or a longer one. */
static size_t command_name(const general_context *c, size_t id, char name[GENERAL_NAME])
{
    for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        if (node(c, child, &info) != LITRYN_OK)
        {
            return 0;
        }
        if (info.kind == LITRYN_SYNTAX_QUALIFIED_NAME)
        {
            const size_t only = first_child(c, child);
            litryn_syntax_node_info part;
            if (only == LITRYN_SYNTAX_NONE || next_sibling(c, only) != LITRYN_SYNTAX_NONE ||
                node(c, only, &part) != LITRYN_OK || part.length > GENERAL_NAME ||
                litryn_source_copy(c->source, c->revision, part.start, part.length, name) !=
                    LITRYN_OK)
            {
                return 0;
            }
            return part.length;
        }
    }
    return 0;
}

static const char *const inline_names[] = {"format", "color", "nobreak", "link",
                                           "strong", "emph",  "strike",  "underline"};
/* Commands that end the paragraph before them and start one after (LANGUAGE "Blocks inside a
 * paragraph"): a kept end stops at them. */
static const char *const block_names[] = {"heading",  "block",    "quote",    "list",    "item",
                                          "figure",   "caption",  "table",    "row",     "cell",
                                          "equation", "verbatim", "contents", "endnotes"};

/* Whether `id` is a scope, and its parts. */
static bool scope_of(const general_context *c, size_t id, const litryn_syntax_node_info *info,
                     scope *out)
{
    const bool wrapper =
        info->kind == LITRYN_SYNTAX_STRONG || info->kind == LITRYN_SYNTAX_EMPHASIS ||
        info->kind == LITRYN_SYNTAX_STRIKE || info->kind == LITRYN_SYNTAX_UNDERLINE ||
        info->kind == LITRYN_SYNTAX_SUPERSCRIPT || info->kind == LITRYN_SYNTAX_SUBSCRIPT;
    size_t body = wrapper ? id : LITRYN_SYNTAX_NONE;
    scope_kind kind = SCOPE_INLINE;
    bool single = false, caption = false, item = false, emptied = false, note = false;
    if (!wrapper)
    {
        if (info->kind != LITRYN_SYNTAX_CONSTRUCT)
        {
            return false;
        }
        bool literal = false;
        for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE;
             child = next_sibling(c, child))
        {
            litryn_syntax_node_info part;
            if (node(c, child, &part) == LITRYN_OK &&
                (part.kind == LITRYN_SYNTAX_CONTENT || part.kind == LITRYN_SYNTAX_LITERAL))
            {
                body = child;
                literal = part.kind == LITRYN_SYNTAX_LITERAL;
                break;
            }
        }
        if (body == LITRYN_SYNTAX_NONE)
        {
            return false;
        }
        char name[GENERAL_NAME];
        const size_t n = command_name(c, id, name);
        kind = literal ? (n == 4 && !memcmp(name, "verb", 4) ? SCOPE_LITERAL : SCOPE_VERBATIM)
               : name_is(name, n, inline_names, sizeof(inline_names) / sizeof(*inline_names))
                   ? SCOPE_INLINE
               : n == 5 && !memcmp(name, "table", 5) ? SCOPE_TABLE
               : n == 3 && !memcmp(name, "row", 3)   ? SCOPE_ROW
               : n == 4 && !memcmp(name, "cell", 4)  ? SCOPE_CELL
                                                     : SCOPE_BLOCK;
        single = kind == SCOPE_BLOCK && n == 7 && !memcmp(name, "heading", 7);
        caption = kind == SCOPE_BLOCK && n == 7 && !memcmp(name, "caption", 7);
        item = kind == SCOPE_BLOCK && n == 4 && !memcmp(name, "item", 4);
        note = kind == SCOPE_BLOCK && ((n == 8 && !memcmp(name, "footnote", 8)) ||
                                       (n == 7 && !memcmp(name, "endnote", 7)));
        emptied = single || (kind == SCOPE_BLOCK && n == 5 &&
                             (!memcmp(name, "block", 5) || !memcmp(name, "quote", 5)));
    }
    /* The body's opening token ends its header; its closing token, or the missing one, ends it. */
    const size_t open = first_child(c, body);
    const size_t close = last_child(c, body);
    litryn_syntax_node_info opened, closed, whole;
    if (open == LITRYN_SYNTAX_NONE || node(c, open, &opened) != LITRYN_OK ||
        opened.kind != LITRYN_SYNTAX_TOKEN || close == open ||
        node(c, close, &closed) != LITRYN_OK || node(c, body, &whole) != LITRYN_OK)
    {
        return false;
    }
    *out = (scope){.node = id,
                   .body = body,
                   .start = info->start,
                   .open_end = opened.start + opened.length,
                   .close_start = closed.kind == LITRYN_SYNTAX_TOKEN ? closed.start
                                                                     : whole.start + whole.length,
                   .end = info->start + info->length,
                   .kind = kind,
                   .single = single,
                   .caption = caption,
                   .item = item,
                   .emptied = emptied,
                   .note = note};
    return out->open_end <= out->close_start;
}

/* The scopes whose bodies hold `at`, outermost first, through paragraphs and standalone
 * commands. */
static litryn_result descend(const general_context *c, size_t id, size_t at, scope_path *path,
                             bool *found)
{
    *found = false;
    for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (info.start > at)
        {
            break;
        }
        if (at > info.start + info.length)
        {
            continue;
        }
        scope s;
        if (scope_of(c, child, &info, &s))
        {
            if (at < s.open_end || at > s.close_start)
            {
                continue;
            }
            if (path->depth == GENERAL_DEPTH)
            {
                path->overflow = true;
                *found = true;
                return LITRYN_OK;
            }
            path->at[path->depth++] = s;
            bool deeper = false;
            if (s.kind != SCOPE_LITERAL && s.kind != SCOPE_VERBATIM)
            {
                r = descend(c, s.body, at, path, &deeper);
            }
            *found = true;
            return r;
        }
        if (info.kind == LITRYN_SYNTAX_PARAGRAPH || info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            bool deeper = false;
            r = descend(c, child, at, path, &deeper);
            if (r != LITRYN_OK || deeper)
            {
                *found = deeper;
                return r;
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result path_of(const general_context *c, size_t at, scope_path *out)
{
    out->depth = 0;
    out->overflow = false;
    bool found = false;
    return descend(c, litryn_syntax_tree_root(c->syntax), at, out, &found);
}

/* Whether a body's child ends the paragraph a kept end runs in. */
static bool paragraph_stop(const general_context *c, size_t id, const litryn_syntax_node_info *info)
{
    if (info->kind == LITRYN_SYNTAX_BLANK_LINE ||
        info->kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT ||
        info->kind == LITRYN_SYNTAX_CELL_SEPARATOR || info->kind == LITRYN_SYNTAX_TOKEN ||
        info->kind == LITRYN_SYNTAX_PARAGRAPH || info->kind == LITRYN_SYNTAX_MISSING)
    {
        return true;
    }
    if (info->kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        return false;
    }
    char name[GENERAL_NAME];
    const size_t n = command_name(c, id, name);
    return name_is(name, n, block_names, sizeof(block_names) / sizeof(*block_names));
}

/* Where the paragraph holding `at` ends, in the body `content` holds it in: past the last
 * text, wrapper or call before a blank line, a block, a cell's edge or the body's end, its
 * trailing spaces left out. */
static litryn_result paragraph_end(const general_context *c, size_t content, size_t at, size_t *out)
{
    *out = at;
    size_t owner = content;
    size_t from = LITRYN_SYNTAX_NONE;
    for (int level = 0; level < 2 && from == LITRYN_SYNTAX_NONE; ++level)
    {
        for (size_t child = first_child(c, owner); child != LITRYN_SYNTAX_NONE;
             child = next_sibling(c, child))
        {
            litryn_syntax_node_info info;
            const litryn_result r = node(c, child, &info);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (info.kind == LITRYN_SYNTAX_TOKEN || info.start > at ||
                at > info.start + info.length ||
                (at == info.start + info.length && next_sibling(c, child) != LITRYN_SYNTAX_NONE &&
                 info.kind != LITRYN_SYNTAX_PARAGRAPH))
            {
                continue;
            }
            if (info.kind == LITRYN_SYNTAX_PARAGRAPH && level == 0)
            {
                owner = child;
            }
            else
            {
                from = child;
            }
            break;
        }
    }
    for (size_t child = from; child != LITRYN_SYNTAX_NONE; child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        const litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (paragraph_stop(c, child, &info))
        {
            break;
        }
        if (info.kind == LITRYN_SYNTAX_SOFT_NEWLINE || info.kind == LITRYN_SYNTAX_TRIVIA ||
            info.kind == LITRYN_SYNTAX_COMMENT)
        {
            continue;
        }
        size_t end = info.start + info.length;
        unsigned char b;
        while (end > info.start && end > at && byte_at(c, end - 1, &b) && (b == ' ' || b == '\t'))
        {
            --end;
        }
        if (end > *out)
        {
            *out = end;
        }
    }
    return LITRYN_OK;
}

/* The child of a body holding the byte `at` (`after`: the byte before it), for the check's
 * region. */
static litryn_result region_child(const general_context *c, size_t body, size_t at, bool after,
                                  size_t *start, size_t *end)
{
    for (size_t child = first_child(c, body); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        const litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (info.kind == LITRYN_SYNTAX_TOKEN)
        {
            continue; /* The body's own braces. */
        }
        const size_t e = info.start + info.length;
        if (after ? info.start < at && at <= e : info.start <= at && at < e)
        {
            *start = info.start;
            *end = e;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The region [*start, *end) of a body's children widened by the child before it and the one
 * after it, so text the edit joins to a neighbour (an atom's name, a paragraph) is checked with
 * it. */
static litryn_result widen(const general_context *c, size_t body, size_t *start, size_t *end)
{
    size_t before = *start, after = *end;
    for (size_t child = first_child(c, body); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        const litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (info.kind == LITRYN_SYNTAX_TOKEN)
        {
            continue;
        }
        const size_t e = info.start + info.length;
        if (e <= *start)
        {
            before = info.start;
        }
        else if (info.start >= *end)
        {
            after = e;
            break;
        }
    }
    *start = before;
    *end = after;
    return LITRYN_OK;
}

/* Append bytes of the source. */
static litryn_result append_source(const general_context *c, litryn_vector *v, size_t from,
                                   size_t to)
{
    if (to <= from)
    {
        return LITRYN_OK;
    }
    const size_t at = v->length;
    litryn_result r = litryn_vector_reserve(v, at + (to - from));
    if (r == LITRYN_OK)
    {
        r = litryn_source_copy(c->source, c->revision, from, to - from,
                               (unsigned char *)v->data + at);
    }
    if (r == LITRYN_OK)
    {
        v->length = at + (to - from);
    }
    return r;
}

static litryn_result append(litryn_vector *v, const void *bytes, size_t length)
{
    return litryn_vector_append(v, bytes, length);
}

/* Typed text appended as typing writes it (litryn_authored_edit_encode_typed). */
static litryn_result encode_typed(litryn_vector *bytes, const void *text, size_t length, bool left,
                                  bool right, bool pipe)
{
    size_t width = 0;
    if (!litryn_authored_edit_encode_typed(NULL, &width, text, length, left, right, pipe))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t at = bytes->length;
    litryn_result r = litryn_vector_reserve(bytes, at + width);
    size_t written = 0;
    if (r == LITRYN_OK &&
        !litryn_authored_edit_encode_typed((unsigned char *)bytes->data + at, &written, text,
                                           length, left, right, pipe))
    {
        r = LITRYN_ERROR_OVERFLOW;
    }
    bytes->length = r == LITRYN_OK ? at + written : at;
    return r;
}

/* Whether the bytes just before `at` end a bare command's name, which a following name
 * character, option list, body or literal group would extend or attach to. */
static bool bare_command_before(const general_context *c, size_t at)
{
    size_t k = at;
    unsigned char b = 0;
    size_t letters = 0;
    while (k && byte_at(c, k - 1, &b) &&
           ((b | 32) >= 'a' && (b | 32) <= 'z' ? true : (b >= '0' && b <= '9') || b == '-') &&
           letters < 64)
    {
        --k;
        ++letters;
    }
    if (!letters || !k || !byte_at(c, k - 1, &b) || b != '\\' || !byte_at(c, k, &b) ||
        (b | 32) < 'a' || (b | 32) > 'z')
    {
        return false;
    }
    size_t slashes = 0;
    while (k > slashes && byte_at(c, k - 1 - slashes, &b) && b == '\\')
    {
        ++slashes;
    }
    return slashes % 2 == 1;
}

static bool name_continues(unsigned char b)
{
    return ((b | 32) >= 'a' && (b | 32) <= 'z') || (b >= '0' && b <= '9') || b == '-' || b == '(' ||
           b == '{' || b == '[';
}

/* The header of a heading's second half after Enter splits it (EDITING "Enter in a heading or a
 * list item"): its `level` and `style` and no id, as ids are unique. */
static litryn_result heading_header(const general_context *c, size_t id, litryn_vector *out)
{
    litryn_result r = append(out, "\\heading", 8);
    bool any = false;
    for (size_t child = first_child(c, id); r == LITRYN_OK && child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        r = node(c, child, &info);
        if (r != LITRYN_OK || info.kind != LITRYN_SYNTAX_ARGUMENTS)
        {
            continue;
        }
        for (size_t arg = first_child(c, child); r == LITRYN_OK && arg != LITRYN_SYNTAX_NONE;
             arg = next_sibling(c, arg))
        {
            litryn_syntax_node_info binding, label;
            const size_t name = first_child(c, arg);
            char word[GENERAL_NAME];
            if (node(c, arg, &binding) != LITRYN_OK || binding.kind != LITRYN_SYNTAX_BINDING ||
                name == LITRYN_SYNTAX_NONE || node(c, name, &label) != LITRYN_OK ||
                label.length > GENERAL_NAME ||
                litryn_source_copy(c->source, c->revision, label.start, label.length, word) !=
                    LITRYN_OK ||
                !((label.length == 5 && !memcmp(word, "level", 5)) ||
                  (label.length == 5 && !memcmp(word, "style", 5))))
            {
                continue;
            }
            r = append(out, any ? ", " : "(", any ? 2 : 1);
            r = r == LITRYN_OK
                    ? append_source(c, out, binding.start, binding.start + binding.length)
                    : r;
            any = true;
        }
    }
    r = r == LITRYN_OK && any ? append(out, ")", 1) : r;
    return r == LITRYN_OK ? append(out, "{", 1) : r;
}

typedef struct planned_edit
{
    size_t start, end, offset, length;
} planned_edit;

/* The comments the deleted bytes [from, to) hold, each kept at the joined paragraph's end. */
static litryn_result kept_comments(const general_context *c, size_t id, size_t from, size_t to,
                                   litryn_vector *out, const unsigned char *ending,
                                   size_t ending_length)
{
    for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const size_t end = info.start + info.length;
        if (info.start >= to)
        {
            break;
        }
        if (end <= from)
        {
            continue;
        }
        if (info.kind == LITRYN_SYNTAX_COMMENT && info.start >= from && end <= to)
        {
            r = append(out, ending, ending_length);
            r = r == LITRYN_OK ? append_source(c, out, info.start, end) : r;
        }
        else if (info.child_count)
        {
            r = kept_comments(c, child, from, to, out, ending, ending_length);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

static bool any_kind(const scope_path *p, size_t from, scope_kind a, scope_kind b, scope_kind d)
{
    for (size_t i = from; i < p->depth; ++i)
    {
        if (p->at[i].kind == a || p->at[i].kind == b || p->at[i].kind == d)
        {
            return true;
        }
    }
    return false;
}

/* Whether [from, to) holds only blank bytes. */
static bool blank_between(const general_context *c, size_t from, size_t to)
{
    unsigned char b;
    for (size_t i = from; i < to; ++i)
    {
        if (!byte_at(c, i, &b) || !blank(b))
        {
            return false;
        }
    }
    return true;
}

static size_t skip_blank(const general_context *c, size_t at, size_t limit)
{
    unsigned char b;
    while (at < limit && byte_at(c, at, &b) && blank(b))
    {
        ++at;
    }
    return at;
}

/* A deletion [start, end) of a table's clearing. */
typedef struct span
{
    size_t start, end;
} span;

/* The text the table cells' parts in [a, b) hold, as deletions in order: every row, cell and
 * separator stays, as do the spacing and comments between them; a wrapper or call the range holds
 * whole goes whole, and one it holds part of keeps its header and closer. */
static litryn_result clear_cells(const general_context *c, size_t body, size_t a, size_t b,
                                 litryn_vector *out)
{
    for (size_t child = first_child(c, body); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const size_t start = info.start, end = info.start + info.length;
        if (end <= a || start >= b || !info.length)
        {
            continue;
        }
        if (info.kind == LITRYN_SYNTAX_TOKEN || info.kind == LITRYN_SYNTAX_CELL_SEPARATOR ||
            info.kind == LITRYN_SYNTAX_TRIVIA || info.kind == LITRYN_SYNTAX_SOFT_NEWLINE ||
            info.kind == LITRYN_SYNTAX_BLANK_LINE || info.kind == LITRYN_SYNTAX_COMMENT)
        {
            continue;
        }
        scope sc;
        if (scope_of(c, child, &info, &sc))
        {
            const bool cells =
                sc.kind == SCOPE_TABLE || sc.kind == SCOPE_ROW || sc.kind == SCOPE_CELL;
            /* Held whole, or its body is: it goes with its header and closer. */
            if (!cells && ((start >= a && end <= b) || (a <= sc.open_end && sc.close_start <= b)))
            {
                const span d = {start, end};
                r = litryn_vector_push(out, &d, sizeof(d));
            }
            else if (!cells && sc.kind != SCOPE_INLINE && sc.kind != SCOPE_LITERAL)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* Part of a block in a cell: not cleared. */
            }
            else
            {
                r = clear_cells(c, sc.body, a, b, out);
            }
        }
        else if (info.kind == LITRYN_SYNTAX_PARAGRAPH ||
                 info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT ||
                 info.kind == LITRYN_SYNTAX_CONTENT)
        {
            r = clear_cells(c, child, a, b, out);
        }
        else if (info.child_count && (start < a || end > b))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Part of a call or value: not cleared. */
        }
        else
        {
            const span d = {start > a ? start : a, end < b ? end : b};
            r = litryn_vector_push(out, &d, sizeof(d));
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

/* Delete, Backspace, typing or Enter over a range from one table cell to another of one table
 * (EDITING "Clearing cells"): the cells' text goes and the table stays; what is typed (Enter: a
 * line break) goes into the first cell, where the range starts. */
static litryn_result plan_clear(const general_context *c, const scope *table, size_t a, size_t b,
                                const unsigned char *text, size_t length, bool line_break,
                                bool pipe, litryn_general_edit *g, bool *planned)
{
    litryn_vector spans = {0};
    litryn_result r = litryn_vector_init(&spans, c->allocator, sizeof(span), _Alignof(span));
    r = r == LITRYN_OK ? clear_cells(c, table->body, a, b, &spans) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&spans);
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    /* Spacing at a cell's edge stays: each deletion loses the blank bytes it starts or ends with
     * beside a kept part (never at the range's own ends), and touching ones merge. */
    span *all = spans.data;
    size_t count = 0;
    for (size_t i = 0; i < spans.length; ++i)
    {
        span d = all[i];
        unsigned char x;
        while (d.start < d.end && d.start != a && byte_at(c, d.start, &x) && blank(x))
        {
            ++d.start;
        }
        while (d.end > d.start && d.end != b && byte_at(c, d.end - 1, &x) && blank(x))
        {
            --d.end;
        }
        if (d.start == d.end)
        {
            continue;
        }
        if (count && all[count - 1].end == d.start)
        {
            all[count - 1].end = d.end;
        }
        else
        {
            all[count++] = d;
        }
    }
    litryn_vector *bytes = &g->bytes;
    /* The text typed goes where the range starts: into the first deletion when it starts there. */
    const size_t inserted_at = 0;
    if (length)
    {
        size_t width = 0;
        if (!litryn_authored_edit_encode_typed(NULL, &width, text, length, false, false, pipe))
        {
            litryn_vector_destroy(&spans);
            return LITRYN_ERROR_OVERFLOW;
        }
        r = litryn_vector_reserve(bytes, width);
        size_t written = 0;
        if (r == LITRYN_OK && litryn_authored_edit_encode_typed(bytes->data, &written, text, length,
                                                                false, false, pipe))
        {
            bytes->length = written;
        }
    }
    else if (line_break)
    {
        r = append(bytes, "\\newline{}", 10);
    }
    const size_t inserted = bytes->length - inserted_at;
    /* Where the range starts, or the start of a wrapper it empties there. */
    const size_t at = count && all[0].start < a ? all[0].start : a;
    const bool first_at_a = count && all[0].start == at;
    for (size_t i = 0; r == LITRYN_OK && i < count + (!first_at_a && inserted ? 1 : 0); ++i)
    {
        /* The insertion alone at a, before every deletion, when none starts there. */
        const bool lone = !first_at_a && inserted && i == 0;
        const span d = lone ? (span){at, at} : all[first_at_a || !inserted ? i : i - 1];
        const bool carries = inserted && (lone || (first_at_a && i == 0));
        const litryn_source_edit edit = {.start = d.start,
                                         .delete_length = d.end - d.start,
                                         .insert_length = carries ? inserted : 0};
        const size_t offset = inserted_at;
        r = litryn_vector_push(&g->edits, &edit, sizeof(edit));
        r = r == LITRYN_OK ? litryn_vector_push(&g->offsets, &offset, sizeof(offset)) : r;
    }
    litryn_vector_destroy(&spans);
    if (r != LITRYN_OK || !g->edits.length)
    {
        return r;
    }
    litryn_source_edit *edits = g->edits.data;
    for (size_t i = 0; i < g->edits.length; ++i)
    {
        edits[i].insert = edits[i].insert_length ? bytes->data : NULL;
    }
    g->region_start = table->start;
    g->region_end = table->end;
    g->post =
        (litryn_authored_edit_post_selection){.source_id = {11103},
                                              .revision = c->revision + 1,
                                              .start = at + inserted,
                                              .length = 0,
                                              .start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                              .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                              .kind = LITRYN_AUTHORED_EDIT_POST_TEXT};
    *planned = true;
    return LITRYN_OK;
}

/* Whether `at` starts a paragraph of the body opening at `open`: the body's edge or a blank line
 * before it, past spaces. *left is where those spaces start. */
static bool paragraph_left(const general_context *c, size_t open, size_t at, size_t *left)
{
    unsigned char x = 0;
    while (at > open && byte_at(c, at - 1, &x) && (x == ' ' || x == '\t'))
    {
        --at;
    }
    *left = at;
    size_t lines = 0;
    for (; at > open && lines < 2; --at)
    {
        if (!byte_at(c, at - 1, &x) || !blank(x))
        {
            return false;
        }
        lines += x == '\n' || (x == '\r' && !(byte_at(c, at, &x) && x == '\n'));
    }
    return *left == open || lines >= 2;
}

/* Whether `at` ends a paragraph of the body closing at `close`, as paragraph_left. */
static bool paragraph_right(const general_context *c, size_t close, size_t at, size_t *right)
{
    unsigned char x = 0;
    while (at < close && byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    *right = at;
    size_t lines = 0;
    for (; at < close && lines < 2; ++at)
    {
        if (!byte_at(c, at, &x) || !blank(x))
        {
            return false;
        }
        lines += x == '\n' || (x == '\r' && !(byte_at(c, at + 1, &x) && x == '\n'));
    }
    return *right == close || lines >= 2;
}

/* Whether [start, end) is a whole paragraph's text among others of the body [open, close): a
 * blank line or the body's edge on each side, past spaces, and other text in the body. */
static bool whole_paragraph(const general_context *c, size_t open, size_t close, size_t start,
                            size_t end)
{
    size_t left = start, right = end;
    return paragraph_left(c, open, start, &left) && paragraph_right(c, close, end, &right) &&
           !(blank_between(c, open, left) && blank_between(c, right, close));
}

static const char *const endings[] = {"\n", "\r\n", "\r"};

static litryn_result plan_edits(const general_context *c, size_t a, size_t b,
                                const unsigned char *text, size_t length,
                                litryn_general_edit_kind kind,
                                litryn_authored_edit_line_ending ending, litryn_general_edit *g,
                                bool *planned)
{
    *planned = false;
    /* A typed line feed is a line break, written `\newline{}` (Shift+Enter); a carriage return
     * is no typed text. */
    for (size_t i = 0; i < length; ++i)
    {
        if (text[i] == '\r')
        {
            return LITRYN_OK;
        }
    }
    scope_path pa, pb;
    litryn_result r = path_of(c, a, &pa);
    r = r == LITRYN_OK ? path_of(c, b, &pb) : r;
    if (r != LITRYN_OK || pa.overflow || pb.overflow)
    {
        return r;
    }
    /* A note's text is a story of its own: a selection from it reaches its end, one into it
     * starts at its start. */
    size_t split = 0;
    while (split < pa.depth && split < pb.depth && pa.at[split].node == pb.at[split].node)
    {
        ++split;
    }
    bool clamped = false;
    for (size_t k = split; k < pa.depth && !clamped; ++k)
    {
        if (pa.at[k].note && pa.at[k].open_end <= a && a <= pa.at[k].close_start)
        {
            b = pa.at[k].close_start;
            r = path_of(c, b, &pb);
            clamped = true;
        }
    }
    for (size_t k = split; k < pb.depth && !clamped; ++k)
    {
        if (pb.at[k].note && pb.at[k].open_end <= b && b <= pb.at[k].close_start)
        {
            a = pb.at[k].open_end;
            r = path_of(c, a, &pa);
            clamped = true;
        }
    }
    if (r != LITRYN_OK || pa.overflow || pb.overflow || a > b)
    {
        return r;
    }
    if (clamped && a == b && !length && kind == LITRYN_GENERAL_EDIT_REPLACE)
    {
        *planned = true; /* The note holds none of the range: nothing to delete. */
        return LITRYN_OK;
    }
    size_t common = 0;
    while (common < pa.depth && common < pb.depth && pa.at[common].node == pb.at[common].node)
    {
        ++common;
    }
    /* A wrapper or `\\verb` whose whole text a deletion takes goes with it. */
    while (kind == LITRYN_GENERAL_EDIT_REPLACE && !length && common > 1 && common == pa.depth &&
           common == pb.depth &&
           (pa.at[common - 1].kind == SCOPE_INLINE || pa.at[common - 1].kind == SCOPE_LITERAL) &&
           a == pa.at[common - 1].open_end && b == pa.at[common - 1].close_start &&
           pa.at[common - 1].close_start != pa.at[common - 1].end)
    {
        a = pa.at[common - 1].start;
        b = pa.at[common - 1].end;
        --common;
        pa.depth = pb.depth = common;
    }
    /* A deletion leaving two spaces side by side takes the later too, as they would show as
     * one. */
    unsigned char spaces[2] = {0, 0};
    if (kind == LITRYN_GENERAL_EDIT_REPLACE && !length && a < b && a &&
        byte_at(c, a - 1, &spaces[0]) && spaces[0] == ' ' && byte_at(c, b, &spaces[1]) &&
        spaces[1] == ' ')
    {
        ++b;
        r = path_of(c, b, &pb);
        if (r != LITRYN_OK || pb.overflow)
        {
            return r;
        }
    }
    /* A deletion leaving its line blank between two lines of text takes the line ending after
     * it too: a blank line would part the paragraph. */
    if (kind == LITRYN_GENERAL_EDIT_REPLACE && !length && a < b)
    {
        unsigned char x = 0;
        size_t left = a, right = b;
        while (left && byte_at(c, left - 1, &x) && (x == ' ' || x == '\t'))
        {
            --left;
        }
        while (byte_at(c, right, &x) && (x == ' ' || x == '\t'))
        {
            ++right;
        }
        bool joins = left && byte_at(c, left - 1, &x) && (x == '\n' || x == '\r');
        if (joins && x == '\n' && left >= 2 && byte_at(c, left - 2, &x) && x == '\r')
        {
            --left;
        }
        for (--left; joins && left && byte_at(c, left - 1, &x) && (x == ' ' || x == '\t');)
        {
            --left;
        }
        joins = joins && left && byte_at(c, left - 1, &x) && x != '\n' && x != '\r';
        joins = joins && byte_at(c, right, &x) && (x == '\n' || x == '\r');
        if (joins)
        {
            right += x == '\r' && byte_at(c, right + 1, &x) && x == '\n' ? 2 : 1;
            size_t next = right;
            while (byte_at(c, next, &x) && (x == ' ' || x == '\t'))
            {
                ++next;
            }
            joins = byte_at(c, next, &x) && x != '\n' && x != '\r';
        }
        if (joins)
        {
            b = right;
            r = path_of(c, b, &pb);
            if (r != LITRYN_OK || pb.overflow)
            {
                return r;
            }
        }
    }
    /* Both ends in one table, in different cells: the cells are cleared. */
    size_t table = common;
    while (table > 0 && pa.at[table - 1].kind != SCOPE_TABLE)
    {
        --table;
    }
    if (table && (any_kind(&pa, common, SCOPE_ROW, SCOPE_CELL, SCOPE_TABLE) ||
                  any_kind(&pb, common, SCOPE_ROW, SCOPE_CELL, SCOPE_TABLE) ||
                  pa.at[common - 1].kind == SCOPE_ROW || pa.at[common - 1].kind == SCOPE_TABLE))
    {
        g->header_count = table - 1;
        for (size_t i = 0; i + 1 < table; ++i)
        {
            g->headers[i][0] = pa.at[i].start;
            g->headers[i][1] = pa.at[i].open_end;
        }
        return plan_clear(c, &pa.at[table - 1], a, b, text, length,
                          kind == LITRYN_GENERAL_EDIT_SPLIT, pa.at[pa.depth - 1].kind == SCOPE_ROW,
                          g, planned);
    }
    /* Both ends in one declaration's text; tables, cells and literal blocks keep their own
     * edits. */
    if (!common || any_kind(&pa, common, SCOPE_TABLE, SCOPE_ROW, SCOPE_CELL) ||
        any_kind(&pb, common, SCOPE_TABLE, SCOPE_ROW, SCOPE_CELL) ||
        any_kind(&pa, common, SCOPE_VERBATIM, SCOPE_VERBATIM, SCOPE_VERBATIM) ||
        any_kind(&pb, common, SCOPE_VERBATIM, SCOPE_VERBATIM, SCOPE_VERBATIM) ||
        pa.at[common - 1].kind == SCOPE_ROW || pa.at[common - 1].kind == SCOPE_TABLE ||
        pa.at[common - 1].kind == SCOPE_LITERAL || pa.at[common - 1].kind == SCOPE_VERBATIM)
    {
        return LITRYN_OK;
    }
    /* Each side's scopes below the common ones: blocks first, then inline wrappers. */
    size_t a_blocks = common, b_blocks = common;
    while (a_blocks < pa.depth && pa.at[a_blocks].kind == SCOPE_BLOCK)
    {
        ++a_blocks;
    }
    while (b_blocks < pb.depth && pb.at[b_blocks].kind == SCOPE_BLOCK)
    {
        ++b_blocks;
    }
    for (size_t i = a_blocks; i < pa.depth; ++i)
    {
        if (pa.at[i].kind == SCOPE_BLOCK)
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = b_blocks; i < pb.depth; ++i)
    {
        if (pb.at[i].kind == SCOPE_BLOCK)
        {
            return LITRYN_OK;
        }
    }
    /* Every scope the rewrite closes or opens again has its closer written. */
    for (size_t i = common; i < pa.depth; ++i)
    {
        if (pa.at[i].close_start == pa.at[i].end)
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = common; i < pb.depth; ++i)
    {
        if (pb.at[i].close_start == pb.at[i].end)
        {
            return LITRYN_OK;
        }
    }
    const unsigned char *le = (const unsigned char *)endings[ending];
    const size_t le_length = strlen(endings[ending]);
    litryn_vector *bytes = &g->bytes;
    planned_edit edits[2];
    size_t count = 0;
    size_t caret = 0;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_edit_post_kind post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    /* The innermost scope the typed text lands in: a literal body takes it as written, a bare
     * row's body escapes a `|`. */
    const scope_kind landing = pa.depth ? pa.at[pa.depth - 1].kind : SCOPE_BLOCK;
    /* The scopes the edit's paragraphs stand in. */
    size_t level = common;
    if (kind == LITRYN_GENERAL_EDIT_SPLIT)
    {
        /* What the selection holds goes; each end keeps its scopes: the earlier's closed, the
         * later's opened again, a paragraph break between. A wrapper, heading or item holding
         * both ends is split too, an item's rest the next item. */
        while (level > 1 && (pa.at[level - 1].kind == SCOPE_INLINE || pa.at[level - 1].single ||
                             pa.at[level - 1].item))
        {
            --level;
        }
        for (size_t k = 0; k < pa.depth; ++k)
        {
            if (!pa.at[k].caption)
            {
                continue;
            }
            /* A caption keeps text: a split leaving none before it is not rewritten. */
            size_t from = a, unused = 0;
            for (size_t i = pa.depth; i > k + 1 && from == pa.at[i - 1].open_end; --i)
            {
                from = pa.at[i - 1].start;
            }
            if (paragraph_left(c, pa.at[k].open_end, from, &unused))
            {
                return LITRYN_OK;
            }
            if (k >= level)
            {
                break; /* Closed on the start's side: the split below. */
            }
            /* A caption holds one paragraph: Enter in it ends the caption and its figure there,
             * and the caption's rest is a paragraph after the figure (EDITING "The general
             * edit"). The caption stands last in its figure. */
            const scope *caption = &pa.at[k];
            const scope *figure = k >= 2 ? &pa.at[k - 1] : NULL;
            if (!figure || figure->kind != SCOPE_BLOCK ||
                !blank_between(c, caption->end, figure->close_start))
            {
                return LITRYN_OK;
            }
            size_t to = b;
            bool empty_end = true;
            for (size_t i = pb.depth; empty_end && i > k + 1; --i)
            {
                empty_end = to == pb.at[i - 1].close_start;
                to = pb.at[i - 1].end;
            }
            empty_end = empty_end && paragraph_right(c, caption->close_start, to, &unused);
            planned_edit e = {a, empty_end ? to : b, bytes->length, 0};
            for (size_t i = pa.depth; r == LITRYN_OK && i > k + 1; --i)
            {
                r = append_source(c, bytes, pa.at[i - 1].close_start, pa.at[i - 1].end);
            }
            r = r == LITRYN_OK ? append_source(c, bytes, caption->close_start, caption->end) : r;
            r = r == LITRYN_OK ? append_source(c, bytes, figure->close_start, figure->end) : r;
            g->comment_start = bytes->length;
            r = r == LITRYN_OK
                    ? kept_comments(c, pa.at[common - 1].body, e.start, e.end, bytes, le, le_length)
                    : r;
            g->comment_end = bytes->length;
            for (int line = 0; r == LITRYN_OK && line < 2; ++line)
            {
                r = append(bytes, le, le_length);
            }
            const size_t rest = bytes->length - e.offset;
            if (r == LITRYN_OK && empty_end)
            {
                r = append(bytes, "\\blankline{}", 12);
            }
            for (size_t i = k + 1; r == LITRYN_OK && !empty_end && i < pb.depth; ++i)
            {
                r = append_source(c, bytes, pb.at[i].start, pb.at[i].open_end);
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            e.length = bytes->length - e.offset;
            caret = e.start + (empty_end ? rest : e.length);
            /* The caption's and the figure's closers where they stood go. */
            const planned_edit closers = {caption->close_start, figure->end, bytes->length, 0};
            if (closers.start == e.end)
            {
                e.end = closers.end;
                edits[count++] = e;
            }
            else
            {
                edits[count++] = e;
                edits[count++] = closers;
            }
            level = k - 1; /* Checked in the figure's parent body. */
            affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            post_kind = empty_end ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE : post_kind;
            break;
        }
        if (!count)
        {
            /* A half the split leaves with no text is an empty paragraph, its scopes gone (EDITING
             * "Enter in a heading or a list item"); an item's stays an empty item. */
            const scope *holder = &pa.at[level - 1];
            const bool item = level < common && pa.at[level].item;
            size_t from = a, to = b, unused = 0;
            bool empty_start = !item;
            for (size_t i = pa.depth; empty_start && i > level; --i)
            {
                empty_start = from == pa.at[i - 1].open_end;
                from = pa.at[i - 1].start;
            }
            empty_start = empty_start && paragraph_left(c, holder->open_end, from, &unused);
            bool empty_end = !item;
            for (size_t i = pb.depth; empty_end && i > level; --i)
            {
                empty_end = to == pb.at[i - 1].close_start;
                to = pb.at[i - 1].end;
            }
            empty_end = empty_end && paragraph_right(c, holder->close_start, to, &unused);
            planned_edit e = {empty_start ? from : a, empty_end ? to : b, bytes->length, 0};
            if (empty_start)
            {
                r = append(bytes, "\\blankline{}", 12);
            }
            for (size_t i = pa.depth; r == LITRYN_OK && !empty_start && i > level; --i)
            {
                r = append_source(c, bytes, pa.at[i - 1].close_start, pa.at[i - 1].end);
            }
            /* Comments the selection held stay, at the earlier half's end. */
            g->comment_start = bytes->length;
            r = r == LITRYN_OK
                    ? kept_comments(c, pa.at[common - 1].body, e.start, e.end, bytes, le, le_length)
                    : r;
            g->comment_end = bytes->length;
            /* Items stand a line apart, paragraphs a blank line. */
            const int lines = item ? 1 : 2;
            for (int k = 0; r == LITRYN_OK && k < lines; ++k)
            {
                r = append(bytes, le, le_length);
            }
            const size_t rest = bytes->length - e.offset;
            if (empty_end && r == LITRYN_OK)
            {
                r = append(bytes, "\\blankline{}", 12);
            }
            for (size_t i = level; r == LITRYN_OK && !empty_end && i < pb.depth; ++i)
            {
                r = i < common && pb.at[i].single
                        ? heading_header(c, pb.at[i].node, bytes)
                        : append_source(c, bytes, pb.at[i].start, pb.at[i].open_end);
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            e.length = bytes->length - e.offset;
            edits[count++] = e;
            caret = e.start + (empty_end ? rest : e.length);
            affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            post_kind = empty_end ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE : post_kind;
        }
    }
    else
    {
        /* A wrapper the selection empties goes with its header: the kept start's when nothing is
         * typed into it, the kept end's when it keeps none of its text. */
        size_t start = a, end = b;
        size_t a_inline = pa.depth;
        while (!length && a_inline > a_blocks && start == pa.at[a_inline - 1].open_end)
        {
            start = pa.at[--a_inline].start;
        }
        size_t b_inline = pb.depth;
        while (b_inline > b_blocks && end == pb.at[b_inline - 1].close_start)
        {
            end = pb.at[--b_inline].end;
        }
        planned_edit e = {start, end, bytes->length, 0};
        unsigned char next = 0;
        const bool more = a_inline > a_blocks || b_inline > b_blocks;
        if (length)
        {
            next = text[0];
        }
        else if (a_inline > a_blocks)
        {
            next = '}';
        }
        else if (b_inline > b_blocks)
        {
            next = '\\';
        }
        else if (!byte_at(c, end, &next))
        {
            next = 0;
        }
        unsigned char previous = 0;
        if (length && text[0] == '[' && start && byte_at(c, start - 1, &previous) &&
            (previous == '}' || previous == ')' || previous == ']'))
        {
            return LITRYN_OK; /* A construct before would take a literal opener as its body. */
        }
        if (bare_command_before(c, start) && name_continues(next))
        {
            r = append(bytes, "{}", 2);
        }
        if (r == LITRYN_OK && length)
        {
            unsigned char before = 0, after = 0;
            const bool left =
                start && byte_at(c, start - 1, &before) && (before == ' ' || before == '\t');
            const bool right = !more && byte_at(c, end, &after) && (after == ' ' || after == '\t');
            if (landing == SCOPE_LITERAL)
            {
                /* As written, where nothing typed can close the body early. */
                for (size_t i = 0; i < length; ++i)
                {
                    if (text[i] == '{' || text[i] == '}' || text[i] == '[' || text[i] == ']' ||
                        text[i] == '\n' || text[i] == '\r')
                    {
                        return LITRYN_OK;
                    }
                }
                r = append(bytes, text, length);
            }
            else
            {
                /* Spaces written beside a typed line break would end or start a line, where
                 * they show nothing: written `\space{}`, as typing writes them. */
                unsigned char x = 0;
                size_t lead = 0, trail = 0;
                while (text[0] == '\n' && start - lead > 0 && byte_at(c, start - lead - 1, &x) &&
                       x == ' ')
                {
                    ++lead;
                }
                while (!more && text[length - 1] == '\n' && byte_at(c, end + trail, &x) && x == ' ')
                {
                    ++trail;
                }
                trail =
                    byte_at(c, end + trail, &x) && x != '\n' && x != '\r' && x != '}' && x != '\\'
                        ? trail
                        : 0;
                e.start -= lead;
                e.end += trail;
                for (size_t i = 0; r == LITRYN_OK && i < lead; ++i)
                {
                    r = encode_typed(bytes, " ", 1, false, true, false);
                }
                r = r == LITRYN_OK ? encode_typed(bytes, text, length, left && !lead,
                                                  right && !trail, landing == SCOPE_ROW)
                                   : r;
                caret = e.start + (bytes->length - e.offset);
                for (size_t i = 0; r == LITRYN_OK && i < trail; ++i)
                {
                    r = encode_typed(bytes, " ", 1, true, false, false);
                }
            }
        }
        if (!length || landing == SCOPE_LITERAL)
        {
            caret = start + (bytes->length - e.offset);
        }
        const bool kept_start = length || (start > 0 && byte_at(c, start - 1, &next) &&
                                           next != '{' && next != '\n' && next != '\r');
        affinity =
            kept_start ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        for (size_t i = a_inline; r == LITRYN_OK && i > a_blocks; --i)
        {
            r = append_source(c, bytes, pa.at[i - 1].close_start, pa.at[i - 1].end);
        }
        for (size_t i = b_blocks; r == LITRYN_OK && i < b_inline; ++i)
        {
            r = append_source(c, bytes, pb.at[i].start, pb.at[i].open_end);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        e.length = bytes->length - e.offset;
        /* The kept start's blocks close after the kept end's paragraph; the kept end's blocks
         * open again before what they keep, or go when they keep nothing. Comments the selection
         * held are kept at the joined paragraph's end. */
        const size_t at_offset = bytes->length;
        r = kept_comments(c, pa.at[common - 1].body, start, end, bytes, le, le_length);
        const bool comments = bytes->length != at_offset;
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (a_blocks == common && b_blocks == common && !comments)
        {
            /* All of a paragraph's text among others leaves its empty paragraph (EDITING
             * "Clearing"); a body's only text leaves its braces empty. */
            const scope *holder = &pa.at[common - 1];
            if (holder->caption && !length && start == holder->open_end &&
                end == holder->close_start)
            {
                return LITRYN_OK; /* A caption holds one paragraph and keeps text. */
            }
            if (holder->emptied && common > 1 && !length && e.length == 0 &&
                blank_between(c, holder->open_end, start) &&
                blank_between(c, end, holder->close_start))
            {
                /* A heading, `\block` or `\quote` emptied goes, an empty paragraph in its
                 * place: the language has no empty heading, and a block keeps text. */
                e.start = holder->start;
                e.end = holder->end;
                level = common - 1; /* Checked in the block's parent body. */
                caret = e.start;
                r = append(bytes, "\\blankline{}", 12);
                e.length = bytes->length - e.offset;
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post_kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            }
            else if (!length && e.length == 0 && common == 1 &&
                     blank_between(c, holder->open_end, start) &&
                     blank_between(c, end, holder->close_start))
            {
                /* A story's whole text deleted leaves its braces empty, its caret line's. */
                e.start = holder->open_end;
                e.end = holder->close_start;
                caret = e.start;
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post_kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
            }
            else if (!length && e.length == 0 && holder->kind != SCOPE_INLINE &&
                     whole_paragraph(c, holder->open_end, holder->close_start, start, end))
            {
                caret = start;
                r = append(bytes, "\\blankline{}", 12);
                e.length = bytes->length - e.offset;
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post_kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            }
            if (!length && e.length == 0 && post_kind == LITRYN_AUTHORED_EDIT_POST_TEXT)
            {
                /* Spaces the caret would follow at its line's end show nothing: before them. */
                unsigned char x = 0;
                size_t back = e.start, ahead = e.end;
                while (back > holder->open_end && byte_at(c, back - 1, &x) &&
                       (x == ' ' || x == '\t'))
                {
                    --back;
                }
                while (byte_at(c, ahead, &x) && (x == ' ' || x == '\t'))
                {
                    ++ahead;
                }
                if (back < e.start && byte_at(c, ahead, &x) && (x == '\n' || x == '\r' || x == '}'))
                {
                    caret -= e.start - back;
                    affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
                }
            }
            edits[count++] = e;
        }
        else
        {
            const scope *inner = b_blocks > common ? &pb.at[b_blocks - 1] : &pb.at[common - 1];
            size_t joined = 0;
            r = paragraph_end(c, inner->body, b, &joined);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (joined < end)
            {
                joined = end;
            }
            /* The deepest of the kept end's blocks keeping something after the paragraph. */
            size_t keeping = common;
            size_t from = joined;
            for (size_t i = b_blocks; i > common; --i)
            {
                const scope *s = &pb.at[i - 1];
                if (!blank_between(c, from, s->close_start))
                {
                    keeping = i;
                    break;
                }
                from = s->end;
            }
            size_t to = keeping < b_blocks ? pb.at[keeping].end : joined;
            if (keeping > common)
            {
                to = skip_blank(c, to, pb.at[keeping - 1].close_start);
            }
            /* The comments go first: move them past this edit's own bytes. */
            litryn_vector tail = {0};
            r = litryn_vector_init(&tail, c->allocator, 1, 1);
            r = r == LITRYN_OK ? append(&tail, (const unsigned char *)bytes->data + at_offset,
                                        bytes->length - at_offset)
                               : r;
            bytes->length = at_offset;
            for (size_t i = a_blocks; r == LITRYN_OK && i > common; --i)
            {
                r = append_source(c, bytes, pa.at[i - 1].close_start, pa.at[i - 1].end);
            }
            g->comment_start = bytes->length;
            r = r == LITRYN_OK ? append(bytes, tail.data, tail.length) : r;
            g->comment_end = bytes->length;
            litryn_vector_destroy(&tail);
            unsigned char after = 0;
            if (r == LITRYN_OK && comments && keeping == common && byte_at(c, to, &after) &&
                after != '\n' && after != '\r')
            {
                r = append(bytes, le, le_length);
            }
            for (int k = 0; r == LITRYN_OK && keeping > common && k < 2; ++k)
            {
                r = append(bytes, le, le_length);
            }
            for (size_t i = common; r == LITRYN_OK && i < keeping; ++i)
            {
                r = append_source(c, bytes, pb.at[i].start, pb.at[i].open_end);
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            planned_edit closing = {joined, to, at_offset, bytes->length - at_offset};
            if (closing.start == e.end)
            {
                e.end = closing.end;
                e.length += closing.length;
                edits[count++] = e;
            }
            else
            {
                edits[count++] = e;
                edits[count++] = closing;
            }
        }
    }
    /* The check's region: the children of the common scope's body the edits reach. */
    const scope *holder = &pa.at[level - 1];
    size_t region_start = 0, region_end = 0, unused = 0;
    r = region_child(c, holder->body, edits[0].start, false, &region_start, &unused);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* An edit at the body's end: from the child it follows. */
        r = region_child(c, holder->body, edits[0].start, true, &region_start, &unused);
    }
    if (r == LITRYN_OK)
    {
        const size_t last = edits[count - 1].end;
        r = region_child(c, holder->body, last, true, &unused, &region_end);
        if (r == LITRYN_ERROR_INVALID_ARGUMENT && last == edits[count - 1].start)
        {
            r = region_child(c, holder->body, last, false, &unused, &region_end);
        }
    }
    if (r != LITRYN_OK)
    {
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    if (region_end < edits[count - 1].end)
    {
        region_end = edits[count - 1].end;
    }
    r = widen(c, holder->body, &region_start, &region_end);
    if (r != LITRYN_OK)
    {
        return r;
    }
    g->region_start = region_start;
    g->region_end = region_end;
    g->header_count = level;
    for (size_t i = 0; i < level; ++i)
    {
        g->headers[i][0] = pa.at[i].start;
        g->headers[i][1] = pa.at[i].open_end;
    }
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit edit = {.start = edits[i].start,
                                         .delete_length = edits[i].end - edits[i].start,
                                         .insert_length = edits[i].length};
        r = litryn_vector_push(&g->edits, &edit, sizeof(edit));
        r = r == LITRYN_OK ? litryn_vector_push(&g->offsets, &edits[i].offset, sizeof(size_t)) : r;
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    litryn_source_edit *all = g->edits.data;
    const size_t *offsets = g->offsets.data;
    for (size_t i = 0; i < count; ++i)
    {
        all[i].insert =
            all[i].insert_length ? (const unsigned char *)bytes->data + offsets[i] : NULL;
        if (i && all[i].start < all[i - 1].start + all[i - 1].delete_length)
        {
            return LITRYN_OK; /* Not disjoint: not planned. */
        }
    }
    g->post = (litryn_authored_edit_post_selection){.source_id = {11103},
                                                    .revision = c->revision + 1,
                                                    .start = caret,
                                                    .length = 0,
                                                    .start_affinity = affinity,
                                                    .end_affinity = affinity,
                                                    .kind = post_kind};
    *planned = true;
    return LITRYN_OK;
}

litryn_result litryn_general_edit_plan(litryn_allocator allocator, const litryn_source *source,
                                       litryn_u64 revision, const litryn_syntax_tree *syntax,
                                       size_t start, size_t end, const void *text, size_t length,
                                       litryn_general_edit_kind kind,
                                       litryn_authored_edit_line_ending ending,
                                       litryn_general_edit **out)
{
    if (!out || !source || !syntax || (!text && length) || start > end ||
        (start == end && kind != LITRYN_GENERAL_EDIT_SPLIT && !length) ||
        end > litryn_source_length(source) || ending > LITRYN_AUTHORED_EDIT_LINE_CR ||
        (kind == LITRYN_GENERAL_EDIT_SPLIT && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_general_edit *g = NULL;
    litryn_result r =
        litryn_allocate(allocator, sizeof(*g), _Alignof(litryn_general_edit), (void **)&g);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *g = (litryn_general_edit){.allocator = allocator, .source = source, .revision = revision};
    r = litryn_vector_init(&g->edits, allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit));
    r = r == LITRYN_OK
            ? litryn_vector_init(&g->offsets, allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&g->bytes, allocator, 1, 1) : r;
    const general_context c = {allocator, source, revision, syntax, litryn_source_length(source)};
    bool planned = false;
    if (r == LITRYN_OK)
    {
        r = plan_edits(&c, start, end, text, length, kind, ending, g, &planned);
    }
    if (r != LITRYN_OK || !planned)
    {
        litryn_general_edit_destroy(g);
        return r;
    }
    *out = g;
    return LITRYN_OK;
}

/* The calls lying whole in [from, to) below `id`, the outermost only: *count of them, the last's
 * extent in [*start, *end). */
static litryn_result calls_within(const general_context *c, size_t id, size_t from, size_t to,
                                  size_t *count, size_t *start, size_t *end)
{
    for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const size_t e = info.start + info.length;
        if (e <= from || info.start >= to || info.kind == LITRYN_SYNTAX_TOKEN)
        {
            continue;
        }
        if (from <= info.start && e <= to &&
            (info.kind == LITRYN_SYNTAX_CONSTRUCT ||
             info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT))
        {
            ++*count;
            *start = info.start;
            *end = e;
            continue;
        }
        r = calls_within(c, child, from, to, count, start, end);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_general_edit_same_paragraph(const litryn_source *source, litryn_u64 revision,
                                                 const litryn_syntax_tree *syntax, size_t a,
                                                 size_t b, bool *same)
{
    if (!source || !syntax || !same || a > litryn_source_length(source) ||
        b > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *same = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path pa, pb;
    litryn_result r = path_of(&c, a, &pa);
    r = r == LITRYN_OK ? path_of(&c, b, &pb) : r;
    if (r != LITRYN_OK || pa.overflow || pb.overflow)
    {
        return r;
    }
    size_t i = 0, j = 0;
    for (;;)
    {
        while (i < pa.depth && (pa.at[i].kind == SCOPE_INLINE || pa.at[i].kind == SCOPE_LITERAL))
        {
            ++i;
        }
        while (j < pb.depth && (pb.at[j].kind == SCOPE_INLINE || pb.at[j].kind == SCOPE_LITERAL))
        {
            ++j;
        }
        if (i == pa.depth || j == pb.depth)
        {
            if (i != pa.depth || j != pb.depth)
            {
                return LITRYN_OK;
            }
            /* No blank line between: one paragraph. */
            unsigned char x = 0;
            size_t lines = 0;
            for (size_t at = a < b ? a : b; at < (a < b ? b : a) && lines < 2; ++at)
            {
                if (!byte_at(&c, at, &x))
                {
                    return LITRYN_OK;
                }
                lines = x == '\n' ? lines + 1 : x == ' ' || x == '\t' || x == '\r' ? lines : 0;
            }
            *same = lines < 2;
            return LITRYN_OK;
        }
        if (pa.at[i].node != pb.at[j].node)
        {
            return LITRYN_OK;
        }
        ++i;
        ++j;
    }
}

litryn_result litryn_general_edit_lone_call(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, size_t *start, size_t *end, bool *found)
{
    if (!source || !syntax || !start || !end || !found || from > to ||
        to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *found = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    size_t count = 0;
    const litryn_result r =
        calls_within(&c, litryn_syntax_tree_root(syntax), from, to, &count, start, end);
    *found = r == LITRYN_OK && count == 1 && blank_between(&c, from, *start) &&
             blank_between(&c, *end, to);
    return r;
}

size_t litryn_general_edit_count(const litryn_general_edit *g)
{
    return g ? g->edits.length : 0;
}

const litryn_source_edit *litryn_general_edit_edits(const litryn_general_edit *g)
{
    return g ? g->edits.data : NULL;
}

litryn_authored_edit_post_selection litryn_general_edit_post(const litryn_general_edit *g)
{
    return g ? g->post : (litryn_authored_edit_post_selection){0};
}

/* The syntax diagnostics and lowering issues of `bytes` lexed, parsed and lowered alone. */
static litryn_result problems_of(litryn_allocator allocator, const unsigned char *bytes,
                                 size_t length, size_t *out)
{
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_result r = litryn_source_create(allocator, bytes, length, &source);
    r = r == LITRYN_OK ? litryn_token_stream_create(allocator, &tokens) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_create(allocator, &syntax) : r;
    r = r == LITRYN_OK ? litryn_token_stream_lex(tokens, source, litryn_source_revision(source))
                       : r;
    r = r == LITRYN_OK
            ? litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source))
            : r;
    r = r == LITRYN_OK ? litryn_authored_lower_full(allocator, source, syntax,
                                                    (litryn_source_id){11103}, &authored)
                       : r;
    size_t count = r == LITRYN_OK ? litryn_syntax_tree_diagnostic_count(syntax) : 0;
    const size_t nodes = r == LITRYN_OK ? litryn_authored_result_node_count(authored) : 0;
    for (size_t i = 0; r == LITRYN_OK && i < nodes; ++i)
    {
        litryn_authored_node_info info;
        r = litryn_authored_result_node(authored, (litryn_authored_handle){(litryn_u32)i}, &info);
        count += r == LITRYN_OK ? info.issue_count : 0;
    }
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    *out = count;
    return r;
}

/* The region in its scopes' headers, before the edit (`edited` false) or after it. */
static litryn_result region_document(const litryn_general_edit *g, bool edited, litryn_vector *out)
{
    const general_context c = {g->allocator, g->source, g->revision, NULL,
                               litryn_source_length(g->source)};
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < g->header_count; ++i)
    {
        r = append_source(&c, out, g->headers[i][0], g->headers[i][1]);
    }
    size_t at = g->region_start;
    const litryn_source_edit *edits = g->edits.data;
    for (size_t i = 0; edited && r == LITRYN_OK && i < g->edits.length; ++i)
    {
        r = append_source(&c, out, at, edits[i].start);
        r = r == LITRYN_OK ? append(out, edits[i].insert, edits[i].insert_length) : r;
        at = edits[i].start + edits[i].delete_length;
    }
    r = r == LITRYN_OK ? append_source(&c, out, at, g->region_end) : r;
    for (size_t i = 0; r == LITRYN_OK && i < g->header_count; ++i)
    {
        r = append(out, "}", 1);
    }
    return r;
}

litryn_result litryn_general_edit_verify(const litryn_general_edit *g, bool *clean)
{
    if (!g || !clean)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *clean = false;
    if (litryn_source_revision(g->source) != g->revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_vector before = {0}, after = {0};
    litryn_result r = litryn_vector_init(&before, g->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&after, g->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? region_document(g, false, &before) : r;
    r = r == LITRYN_OK ? region_document(g, true, &after) : r;
    size_t old_problems = 0, new_problems = 0;
    r = r == LITRYN_OK ? problems_of(g->allocator, before.data, before.length, &old_problems) : r;
    r = r == LITRYN_OK ? problems_of(g->allocator, after.data, after.length, &new_problems) : r;
    *clean = r == LITRYN_OK && new_problems <= old_problems;
    /* No retained `--` moves to or from a line's start (FRONTEND "Comments and Lua"): checked
     * with the kept comments' own dashes masked, which start their lines by design. */
    litryn_vector masked = {0};
    litryn_vector edits = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&masked, g->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&edits, g->allocator, sizeof(litryn_source_edit),
                                            _Alignof(litryn_source_edit))
                       : r;
    r = r == LITRYN_OK ? append(&masked, g->bytes.data, g->bytes.length) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&edits, g->edits.data, g->edits.length) : r;
    if (r == LITRYN_OK && *clean)
    {
        unsigned char *bytes = masked.data;
        for (size_t i = g->comment_start; i < g->comment_end; ++i)
        {
            bytes[i] = bytes[i] == '-' ? 'x' : bytes[i];
        }
        litryn_source_edit *all = edits.data;
        const size_t *offsets = g->offsets.data;
        for (size_t i = 0; i < edits.length; ++i)
        {
            all[i].insert = all[i].insert_length ? bytes + offsets[i] : NULL;
        }
        bool hazard = false;
        r = litryn_source_comment_prefix_hazard(g->source, g->revision, all, edits.length, &hazard);
        *clean = r == LITRYN_OK && !hazard;
    }
    litryn_vector_destroy(&masked);
    litryn_vector_destroy(&edits);
    litryn_vector_destroy(&before);
    litryn_vector_destroy(&after);
    return r;
}

void litryn_general_edit_destroy(litryn_general_edit *g)
{
    if (!g)
    {
        return;
    }
    litryn_vector_destroy(&g->edits);
    litryn_vector_destroy(&g->offsets);
    litryn_vector_destroy(&g->bytes);
    litryn_deallocate(g->allocator, g, sizeof(*g), _Alignof(litryn_general_edit));
}
