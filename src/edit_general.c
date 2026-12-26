#include "edit_general.h"

#include "authored_wrapper.h"
#include "litryn/authored.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "source_form.h"
#include "syntax_internal.h"

#include <string.h>

enum
{
    GENERAL_DEPTH = 64, /* Scopes nested deeper than this are not rewritten. */
    GENERAL_NAME = 16,  /* A command name read to classify it; longer names are blocks. */
};

/* How a scope's body takes part in a rewrite. INLINE closes after the kept start and opens again
 * before the kept end; BLOCK is a paragraph's kind (or holds paragraphs); LITERAL is \\verb's
 * literal body, closed and opened again as INLINE is; VERBATIM is `\\verbatim`'s or
 * `\\equation`'s, a block whose body is one paragraph of literal text; TABLE, ROW and CELL keep
 * their own edits. Any other command with a literal group for its body (`\\heading[[…]]`) has
 * its name's kind, its `literal` set. */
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
    bool caption; /* A figure's or a table's caption, which holds one paragraph. */
    bool item;    /* A list's item: Enter makes its rest the next item. */
    bool line;    /* Its empty body is one empty line of its own kind (LANGUAGE "Empty blocks"). */
    bool flow;    /* A heading, `\block` or `\quote`: a paragraph, or paragraphs, of its text. */
    bool note;    /* A footnote's or endnote's text, a story of its own. */
    bool literal; /* Its body is literal text: a literal group, or a brace-literal body. */
    bool maths;   /* An `\\equation`'s: its literal body is maths, which takes no text. */
} scope;

typedef struct scope_path
{
    scope at[GENERAL_DEPTH];
    const char *margin; /* The binding enclosing a margin story in the check. */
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
    const litryn_vector *free; /* litryn_authored_origin, in order: objects standing free. */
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
    const char *margin;
    /* The kept comments' bytes in `bytes`, written at a line's start by design. */
    size_t comment_start, comment_end;
    /* size_t: where in `bytes` the name end of each atom the plan writes stands, dropped where
     * nothing would continue the name (end_atoms); retained source is never among them. */
    litryn_vector atoms;
    bool pasted; /* What goes in is copied source, with the line ending it is written with. */
    const char *ending;
    size_t shed[2][2]; /* Its first and last block's header, where the text joins without it. */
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

static size_t previous_sibling(const general_context *c, size_t id)
{
    return litryn_syntax_previous_sibling(c->syntax, id);
}

static size_t last_child(const general_context *c, size_t id)
{
    return litryn_syntax_last_child(c->syntax, id);
}

/* The first child of `id` that ends at or after `at`, where a walk over the children at a place or
 * in a range begins: those before it, as many as the text before it has, are not read. */
static size_t child_reaching(const general_context *c, size_t id, size_t at)
{
    return litryn_syntax_child_reaching(c->syntax, id, at);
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
static const char *const block_names[] = {
    "heading", "block", "quote", "title", "author",   "list",     "item",     "figure",
    "caption", "table", "row",   "cell",  "equation", "verbatim", "contents", "endnotes"};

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
    bool single = false, caption = false, item = false, flow = false, note = false;
    bool literal = false, maths = false;
    if (!wrapper)
    {
        if (info->kind != LITRYN_SYNTAX_CONSTRUCT)
        {
            return false;
        }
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
        const bool verb = n == 4 && !memcmp(name, "verb", 4);
        maths = literal && n == 8 && !memcmp(name, "equation", 8);
        kind = literal && verb                                                  ? SCOPE_LITERAL
               : literal && (maths || (n == 8 && !memcmp(name, "verbatim", 8))) ? SCOPE_VERBATIM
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
        flow = single || (kind == SCOPE_BLOCK &&
                          ((n == 5 && (!memcmp(name, "block", 5) || !memcmp(name, "quote", 5) ||
                                       !memcmp(name, "title", 5))) ||
                           (n == 6 && !memcmp(name, "author", 6))));
    }
    /* The body's opening token ends its header; its closing token, or the missing one, ends it. */
    const size_t open = first_child(c, body);
    const size_t close = last_child(c, body);
    litryn_syntax_node_info opened;
    litryn_syntax_node_info closed;
    litryn_syntax_node_info whole;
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
                   .line = flow || caption || item || note || kind == SCOPE_CELL,
                   .flow = flow,
                   .note = note,
                   .literal = literal,
                   .maths = maths};
    return out->open_end <= out->close_start;
}

/* The child of the given kind spanning the byte at 'at'. */
static size_t child_at(const general_context *c, size_t parent, size_t at, litryn_syntax_kind kind)
{
    const size_t id = child_reaching(c, parent, at + 1);
    litryn_syntax_node_info part;
    return id != LITRYN_SYNTAX_NONE && node(c, id, &part) == LITRYN_OK && part.kind == kind &&
                   part.start <= at
               ? id
               : LITRYN_SYNTAX_NONE;
}

/* A header or footer is a separate story, including when written by a page in a
 * paginate. Follow just its binding, directly or through one page key, never another
 * argument. The caller has already proved authority for the particular copy. */
static bool margin_scope(const general_context *c, size_t command, size_t at, scope *out,
                         const char **margin)
{
    static const char *const owners[] = {"document", "paginate", "page"};
    static const char *const fields[] = {"header", "footer"};
    static const char *const keys[] = {"first", "left", "right", "rest"};
    char name[GENERAL_NAME];
    const size_t n = command_name(c, command, name);
    if (!name_is(name, n, owners, sizeof(owners) / sizeof(*owners)))
    {
        return false;
    }
    size_t parent = child_at(c, command, at, LITRYN_SYNTAX_ARGUMENTS);
    const char *binding = NULL;
    while (parent != LITRYN_SYNTAX_NONE)
    {
        const size_t id = child_at(c, parent, at, LITRYN_SYNTAX_BINDING);
        litryn_syntax_node_info label;
        litryn_syntax_node_info value;
        if (id == LITRYN_SYNTAX_NONE || node(c, first_child(c, id), &label) != LITRYN_OK ||
            label.length > GENERAL_NAME ||
            litryn_source_copy(c->source, c->revision, label.start, label.length, name) !=
                LITRYN_OK ||
            !(binding ? name_is(name, label.length, keys, sizeof(keys) / sizeof(*keys))
                      : name_is(name, label.length, fields, sizeof(fields) / sizeof(*fields))))
        {
            return false;
        }
        const size_t body = last_child(c, id);
        if (node(c, body, &value) != LITRYN_OK)
        {
            return false;
        }
        if (!binding)
        {
            binding = name[0] == 'h' ? "\\document(header:" : "\\document(footer:";
            if (value.kind == LITRYN_SYNTAX_RECORD)
            {
                parent = body;
                continue;
            }
        }
        litryn_syntax_node_info open;
        litryn_syntax_node_info close;
        if (value.kind != LITRYN_SYNTAX_CONTENT ||
            node(c, first_child(c, body), &open) != LITRYN_OK ||
            node(c, last_child(c, body), &close) != LITRYN_OK || open.kind != LITRYN_SYNTAX_TOKEN ||
            close.kind != LITRYN_SYNTAX_TOKEN || at < open.start + open.length || at > close.start)
        {
            return false;
        }
        *out = (scope){.node = body,
                       .body = body,
                       .kind = SCOPE_BLOCK,
                       .start = open.start,
                       .open_end = open.start + open.length,
                       .close_start = close.start,
                       .end = close.start + close.length};
        *margin = binding;
        return true;
    }
    return false;
}

/* The scopes whose bodies hold `at`, outermost first, through paragraphs and standalone
 * commands. */
static litryn_result descend(const general_context *c, size_t id, size_t at, scope_path *path,
                             bool *found)
{
    *found = false;
    for (size_t child = child_reaching(c, id, at); child != LITRYN_SYNTAX_NONE;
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
        scope s;
        bool holds = scope_of(c, child, &info, &s);
        if ((!holds || at < s.open_end) && info.kind == LITRYN_SYNTAX_CONSTRUCT && !path->margin &&
            margin_scope(c, child, at, &s, &path->margin))
        {
            path->depth = 0;
            holds = true;
        }
        if (holds && at >= s.open_end && at <= s.close_start)
        {
            if (path->depth == GENERAL_DEPTH)
            {
                path->overflow = true;
                *found = true;
                return LITRYN_OK;
            }
            path->at[path->depth++] = s;
            bool deeper = false;
            if (!s.literal)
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
    out->margin = NULL;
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
        for (size_t child = child_reaching(c, owner, at); child != LITRYN_SYNTAX_NONE;
             child = next_sibling(c, child))
        {
            litryn_syntax_node_info info;
            const litryn_result r = node(c, child, &info);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (info.start > at)
            {
                break;
            }
            if (info.kind == LITRYN_SYNTAX_TOKEN ||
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

/* The child of a body holding the byte `at` (`after`: the byte before it), none of the body's own
 * braces, for the check's region. */
static litryn_result region_child(const general_context *c, size_t body, size_t at, bool after,
                                  size_t *start, size_t *end)
{
    const size_t child = child_reaching(c, body, after ? at : at + 1);
    litryn_syntax_node_info info;
    if (child == LITRYN_SYNTAX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result r = node(c, child, &info);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (info.kind == LITRYN_SYNTAX_TOKEN || (after ? info.start >= at : info.start > at))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *start = info.start;
    *end = info.start + info.length;
    return LITRYN_OK;
}

/* The region [*start, *end) of a body's children widened by the child before it and the one
 * after it, so text the edit joins to a neighbour (an atom's name, a paragraph) is checked with
 * it. */
static litryn_result widen(const general_context *c, size_t body, size_t *start, size_t *end)
{
    size_t before = *start;
    size_t after = *end;
    litryn_syntax_node_info info;
    const size_t past = child_reaching(c, body, *start + 1);
    for (size_t child = past != LITRYN_SYNTAX_NONE ? previous_sibling(c, past)
                                                   : last_child(c, body);
         child != LITRYN_SYNTAX_NONE; child = previous_sibling(c, child))
    {
        const litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (info.kind != LITRYN_SYNTAX_TOKEN) /* None of the body's own braces. */
        {
            before = info.start;
            break;
        }
    }
    for (size_t child = child_reaching(c, body, *end); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        const litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const size_t e = info.start + info.length;
        if (info.kind != LITRYN_SYNTAX_TOKEN && info.start >= *end && e > *start)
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

/* The atoms the plan writes, each ended by LITRYN_EDIT_NAME_END until end_atoms drops it. */
static const char *const written_atoms[] = {"\\newline", "\\blankline", "\\space", "\\tab"};

/* Keeps the name end of each atom in g->bytes [from, to), the plan's own bytes: typed text as
 * typing writes it, or literal text written as text. */
static litryn_result written(litryn_general_edit *g, size_t from, size_t to)
{
    const unsigned char *bytes = g->bytes.data;
    const size_t end = sizeof(LITRYN_EDIT_NAME_END) - 1;
    litryn_result r = LITRYN_OK;
    for (size_t i = from; r == LITRYN_OK && i < to;)
    {
        if (bytes[i] != '\\')
        {
            ++i;
            continue;
        }
        size_t width = 0;
        for (size_t a = 0; a < sizeof(written_atoms) / sizeof(*written_atoms) && !width; ++a)
        {
            const size_t n = strlen(written_atoms[a]);
            width = to - i >= n + end && !memcmp(bytes + i, written_atoms[a], n) &&
                            !memcmp(bytes + i + n, LITRYN_EDIT_NAME_END, end)
                        ? n
                        : 0;
        }
        if (!width)
        {
            i += 2; /* An escape, or another command the plan writes, holding no backslash. */
            continue;
        }
        const size_t at = i + width;
        r = litryn_vector_push(&g->atoms, &at, sizeof(at));
        i = at + end;
    }
    return r;
}

/* Appends the atom `name` (`\\newline`, `\\blankline`), ended where end_atoms decides. */
static litryn_result atom(litryn_general_edit *g, const char *name)
{
    const size_t from = g->bytes.length;
    litryn_result r = append(&g->bytes, name, strlen(name));
    r = r == LITRYN_OK ? append(&g->bytes, LITRYN_EDIT_NAME_END, sizeof(LITRYN_EDIT_NAME_END) - 1)
                       : r;
    return r == LITRYN_OK ? written(g, from, g->bytes.length) : r;
}

/* The `|` of source written into a bare row that would end its cell there: their offsets. */
static litryn_result row_separators(litryn_allocator allocator, const unsigned char *text,
                                    size_t length, litryn_vector *out)
{
    static const char opener[] = "\\row{";
    const size_t by = sizeof(opener) - 1;
    litryn_vector row = {0};
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_result r = litryn_vector_init(&row, allocator, 1, 1);
    r = r == LITRYN_OK ? append(&row, opener, by) : r;
    r = r == LITRYN_OK ? append(&row, text, length) : r;
    r = r == LITRYN_OK ? append(&row, "}", 1) : r;
    r = r == LITRYN_OK ? litryn_source_create(allocator, row.data, row.length, &source) : r;
    r = r == LITRYN_OK ? litryn_token_stream_create(allocator, &tokens) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_create(allocator, &syntax) : r;
    r = r == LITRYN_OK ? litryn_token_stream_lex(tokens, source, litryn_source_revision(source))
                       : r;
    r = r == LITRYN_OK
            ? litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source))
            : r;
    for (size_t id = 0; r == LITRYN_OK && id < litryn_syntax_tree_node_count(syntax); ++id)
    {
        litryn_syntax_node_info info;
        r = litryn_syntax_tree_node(syntax, id, &info);
        if (r == LITRYN_OK && info.kind == LITRYN_SYNTAX_CELL_SEPARATOR && info.start >= by)
        {
            const size_t at = info.start - by;
            r = litryn_vector_push(out, &at, sizeof(at));
        }
    }
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    litryn_vector_destroy(&row);
    return r;
}

/* Source with line feeds for line endings, written with the document's. */
static litryn_result append_lines(litryn_vector *out, const unsigned char *text, size_t length,
                                  const char *ending)
{
    litryn_result r = LITRYN_OK;
    for (size_t at = 0; r == LITRYN_OK && at < length;)
    {
        const unsigned char *line = memchr(text + at, '\n', length - at);
        const size_t end = line ? (size_t)(line - text) : length;
        r = append(out, text + at, end - at);
        r = r == LITRYN_OK && line ? append(out, ending, strlen(ending)) : r;
        at = end + (line != NULL);
    }
    return r;
}

/* A paste's source put where typed text goes: as it is written, the spaces at its edges as typing
 * writes them beside others, a `|` escaped in a bare row, and a bare name at its end ended where
 * end_atoms decides. */
static litryn_result append_pasted(litryn_general_edit *g, const unsigned char *text, size_t length,
                                   bool left, bool right, bool pipe)
{
    size_t lead = 0;
    size_t tail = 0;
    while (lead < length && text[lead] == ' ')
    {
        ++lead;
    }
    while (tail < length - lead && text[length - 1 - tail] == ' ')
    {
        ++tail;
    }
    const unsigned char *own = text + lead;
    const size_t size = length - lead - tail;
    litryn_vector cells = {0};
    litryn_result r = litryn_vector_init(&cells, g->allocator, sizeof(size_t), _Alignof(size_t));
    r = r == LITRYN_OK && pipe ? row_separators(g->allocator, own, size, &cells) : r;
    r = r == LITRYN_OK && lead ? encode_typed(&g->bytes, text, lead, left, false, false) : r;
    const size_t *cell = cells.data;
    size_t at = 0;
    for (size_t i = 0; r == LITRYN_OK && i < cells.length; ++i)
    {
        r = append_lines(&g->bytes, own + at, cell[i] - at, g->ending);
        r = r == LITRYN_OK ? append(&g->bytes, "\\", 1) : r;
        at = cell[i];
    }
    r = r == LITRYN_OK ? append_lines(&g->bytes, own + at, size - at, g->ending) : r;
    if (r == LITRYN_OK && litryn_fragment_ends_bare(own, size))
    {
        const size_t name = g->bytes.length;
        r = litryn_vector_push(&g->atoms, &name, sizeof(name));
        r = r == LITRYN_OK
                ? append(&g->bytes, LITRYN_EDIT_NAME_END, sizeof(LITRYN_EDIT_NAME_END) - 1)
                : r;
    }
    r = r == LITRYN_OK && tail ? encode_typed(&g->bytes, own + size, tail, false, right, false) : r;
    litryn_vector_destroy(&cells);
    return r;
}

/* Typed text appended to the plan's bytes as typing writes it, or a paste's source. */
static litryn_result append_typed(litryn_general_edit *g, const void *text, size_t length,
                                  bool left, bool right, bool pipe)
{
    if (g->pasted)
    {
        return append_pasted(g, text, length, left, right, pipe);
    }
    const size_t from = g->bytes.length;
    const litryn_result r = encode_typed(&g->bytes, text, length, left, right, pipe);
    return r == LITRYN_OK ? written(g, from, g->bytes.length) : r;
}

/* Moves the kept atoms at or after `from` in g->bytes by `delta` (modulo, so a negative one too).
 */
static void move_atoms(litryn_general_edit *g, size_t from, size_t to, size_t delta)
{
    size_t *at = g->atoms.data;
    for (size_t i = 0; i < g->atoms.length; ++i)
    {
        at[i] += at[i] >= from && at[i] < to ? delta : 0;
    }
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
            litryn_syntax_node_info binding;
            litryn_syntax_node_info label;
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
    for (size_t child = child_reaching(c, id, from); child != LITRYN_SYNTAX_NONE;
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

/* The literal text of a scope's literal body: between its opener and its closer, the line
 * endings that belong to them left out (FRONTEND "Literal groups"). */
static void payload_of(const general_context *c, const scope *s, size_t *from, size_t *to)
{
    *from = s->open_end;
    *to = s->close_start;
    for (size_t child = first_child(c, s->body); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        if (node(c, child, &info) != LITRYN_OK)
        {
            return;
        }
        if (info.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD)
        {
            *from = info.start;
            *to = info.start + info.length;
            return;
        }
        if (info.kind == LITRYN_SYNTAX_TRIVIA && info.start == s->open_end)
        {
            *from = *to = info.start + info.length;
        }
    }
}

/* Whether literal text fits the body of `s` where it is written: a brace-literal body takes no
 * brace, a literal group no `]` (either could end it), and neither a carriage return or a line
 * ending at the text's end, which its closer would take; a `\\verb`'s delimiters follow its text
 * (literal_respelled), which takes both. */
static bool literal_fits(const general_context *c, const scope *s, const unsigned char *text,
                         size_t length)
{
    unsigned char opener = 0;
    const bool brace = byte_at(c, s->open_end - 1, &opener) && opener == '{';
    for (size_t i = 0; i < length; ++i)
    {
        if (text[i] == '\r' || (text[i] == '\n' && (s->maths || i + 1 == length)) ||
            (s->kind != SCOPE_LITERAL &&
             (brace ? text[i] == '{' || text[i] == '}' : text[i] == ']')))
        {
            return false;
        }
    }
    return true;
}

static litryn_result push_byte(litryn_vector *out, unsigned char byte)
{
    return append(out, &byte, 1);
}

bool litryn_literal_closes(const unsigned char *payload, size_t length, size_t level)
{
    for (size_t i = 0; i < length; ++i)
    {
        if (payload[i] != ']')
        {
            continue;
        }
        size_t k = i + 1;
        size_t equals = 0;
        while (k < length && payload[k] == '=' && equals < level)
        {
            ++k;
            ++equals;
        }
        /* At the end, the closer's own first `]` completes the one begun here. */
        if (equals == level && (k == length || payload[k] == ']'))
        {
            return true;
        }
    }
    return false;
}

/* A `\\verb` whose text changes: whether its delimiters would no longer read the text back
 * (braces that do not balance, a group's closer in it), and then the literal group's that do. */
typedef struct respelling
{
    size_t open, close_end; /* Its opener's start and its closer's end. */
    size_t level;
    bool needed;
} respelling;

static litryn_result literal_respelled(const general_context *c, const scope *s,
                                       const unsigned char *text, size_t length, respelling *out)
{
    litryn_syntax_node_info body;
    unsigned char opener = 0;
    const litryn_result r = node(c, s->body, &body);
    *out = (respelling){.open = body.start, .close_end = s->end};
    if (r != LITRYN_OK || s->kind != SCOPE_LITERAL || !byte_at(c, body.start, &opener))
    {
        return r;
    }
    if (opener == '{')
    {
        size_t depth = 0;
        for (size_t i = 0; i < length && !out->needed; ++i)
        {
            out->needed = text[i] == '}' && !depth;
            depth += text[i] == '{';
            depth -= text[i] == '}' && depth;
        }
        out->needed = out->needed || depth;
    }
    else
    {
        out->level = s->open_end - body.start - 2;
        out->needed = litryn_literal_closes(text, length, out->level);
    }
    while (out->needed && litryn_literal_closes(text, length, out->level))
    {
        ++out->level;
    }
    return r;
}

/* A literal group's opener (`bracket` `[`) or closer of a level. */
static litryn_result literal_delimiter(litryn_vector *out, char bracket, size_t level)
{
    litryn_result r = push_byte(out, (unsigned char)bracket);
    for (size_t i = 0; r == LITRYN_OK && i < level; ++i)
    {
        r = push_byte(out, '=');
    }
    return r == LITRYN_OK ? push_byte(out, (unsigned char)bracket) : r;
}

/* The indentation a `\\verbatim`'s lines share, which it does not show (LANGUAGE "Code and
 * listings"): its width in bytes, and *end, where its shown text ends (a last line of only spaces
 * and tabs, with the line ending before it, is not shown). */
static size_t verbatim_indent(const general_context *c, size_t from, size_t to, size_t *end)
{
    size_t shared = SIZE_MAX;
    size_t first = from;
    size_t line = from;
    unsigned char x = 0;
    *end = to;
    for (size_t p = from; p <= to; ++p)
    {
        const bool ends = p == to || !byte_at(c, p, &x) || x == '\n' || x == '\r';
        if (!ends)
        {
            continue;
        }
        size_t ws = line;
        while (ws < p && byte_at(c, ws, &x) && (x == ' ' || x == '\t'))
        {
            ++ws;
        }
        if (ws < p)
        {
            /* A line holding text: the indentation is the run all such lines begin with. */
            size_t n = 0;
            const size_t limit = shared == SIZE_MAX ? ws - line : shared;
            unsigned char y = 0;
            while (n < limit && n < ws - line &&
                   (shared == SIZE_MAX ||
                    (byte_at(c, line + n, &x) && byte_at(c, first + n, &y) && x == y)))
            {
                ++n;
            }
            if (shared == SIZE_MAX)
            {
                first = line;
            }
            shared = n;
        }
        else if (p == to && line > from)
        {
            /* The last line, spaces and tabs alone: not shown, nor the line ending before it. */
            size_t e = line - 1;
            if (e > from && byte_at(c, e, &x) && x == '\n' && byte_at(c, e - 1, &x) && x == '\r')
            {
                --e;
            }
            *end = e;
        }
        if (p < to && byte_at(c, p, &x) && x == '\r' && byte_at(c, p + 1, &x) && x == '\n')
        {
            ++p;
        }
        line = p + 1;
    }
    return shared == SIZE_MAX ? 0 : shared;
}

/* Literal text [from, to) of the literal body of `owner` written as text shows it. Of a
 * `\\verbatim` (its lines' shared indentation left out): escaped as typing writes it, a line
 * ending `\\newline`, a tab `\\tab` (each ended by `()` where what follows needs it), two hyphens
 * starting a line `\\--`. Of a literal group in text, where spaces and line endings show as text's
 * whitespace: each run of them one space. `left` and `right`: a space stands beside it;
 * `line_start`: it starts a source line. */
static litryn_result literal_to_text(const general_context *c, const scope *owner, size_t from,
                                     size_t to, bool left, bool right, bool line_start,
                                     litryn_vector *out)
{
    const bool lines = owner->kind == SCOPE_VERBATIM;
    size_t payload = 0;
    size_t payload_end = 0;
    size_t shown = to;
    size_t indent = 0;
    size_t line = from;
    payload_of(c, owner, &payload, &payload_end);
    unsigned char x = 0;
    if (lines)
    {
        indent = verbatim_indent(c, payload, payload_end, &shown);
        while (line > payload && byte_at(c, line - 1, &x) && x != '\n' && x != '\r')
        {
            --line;
        }
    }
    const size_t end = to < shown ? to : shown;
    litryn_vector text = {0};
    litryn_result r = litryn_vector_init(&text, c->allocator, 1, 1);
    for (size_t p = from; r == LITRYN_OK && p < end; ++p)
    {
        if (!byte_at(c, p, &x))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (lines && (x == '\n' || x == '\r'))
        {
            r = push_byte(&text, '\n');
            if (x == '\r' && byte_at(c, p + 1, &x) && x == '\n')
            {
                ++p;
            }
            line = p + 1;
        }
        else if (lines && p - line < indent)
        {
            continue; /* The shared indentation, not shown. */
        }
        else if (!lines && (x == ' ' || x == '\t' || x == '\n' || x == '\r'))
        {
            r = text.length && ((unsigned char *)text.data)[text.length - 1] == ' '
                    ? LITRYN_OK
                    : push_byte(&text, ' ');
        }
        else
        {
            r = push_byte(&text, x);
        }
    }
    const unsigned char *t = text.data;
    const size_t n = text.length;
    size_t piece = 0;
    if (r == LITRYN_OK && line_start && n >= 2 && t[0] == '-' && t[1] == '-' &&
        (n == 2 || t[2] == ' ' || t[2] == '\t' || t[2] == '\n'))
    {
        r = append(out, "\\--", 3);
        piece = 2;
    }
    for (size_t i = piece; r == LITRYN_OK && i <= n; ++i)
    {
        if (i < n && t[i] != '\t')
        {
            continue;
        }
        if (i > piece)
        {
            r = encode_typed(out, t + piece, i - piece, piece == 0 && left, i == n && right, false);
        }
        if (r == LITRYN_OK && i < n)
        {
            r = append(out, "\\tab" LITRYN_EDIT_NAME_END, 4 + sizeof(LITRYN_EDIT_NAME_END) - 1);
        }
        piece = i + 1;
    }
    litryn_vector_destroy(&text);
    return r;
}

static bool ends_in_space(const litryn_vector *out)
{
    return out->length && ((const unsigned char *)out->data)[out->length - 1] == ' ';
}

/* The text [from, to) under `id` as literal text, when it is text alone: words (a run of spaces
 * or a line break among them is one space), escapes, `\\space`, `\\newline`, `\\tab` and
 * `\\verb`. *fits is cleared by anything else (formatting, a field, a comment, a blank line). */
static litryn_result text_to_literal(const general_context *c, size_t id, size_t from, size_t to,
                                     litryn_vector *out, bool *fits)
{
    litryn_result r = LITRYN_OK;
    for (size_t child = child_reaching(c, id, from);
         r == LITRYN_OK && *fits && child != LITRYN_SYNTAX_NONE; child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        r = node(c, child, &info);
        const size_t start = info.start;
        const size_t end = info.start + info.length;
        if (r != LITRYN_OK || end <= from || !info.length)
        {
            continue;
        }
        if (start >= to)
        {
            break;
        }
        const size_t lo = start > from ? start : from;
        const size_t hi = end < to ? end : to;
        const bool whole = lo == start && hi == end;
        if (info.kind == LITRYN_SYNTAX_RAW_CONTENT)
        {
            for (size_t i = lo; r == LITRYN_OK && i < hi; ++i)
            {
                unsigned char x = 0;
                if (!byte_at(c, i, &x))
                {
                    *fits = false;
                }
                else if (x == ' ' || x == '\t' || x == '\n' || x == '\r')
                {
                    r = ends_in_space(out) ? LITRYN_OK : push_byte(out, ' ');
                }
                else
                {
                    r = push_byte(out, x);
                }
            }
        }
        else if (info.kind == LITRYN_SYNTAX_SOFT_NEWLINE)
        {
            r = ends_in_space(out) ? LITRYN_OK : push_byte(out, ' ');
        }
        else if (info.kind == LITRYN_SYNTAX_PROSE_ESCAPE && whole)
        {
            /* `\\-` is a discretionary hyphen, no character. */
            unsigned char second = 0;
            if (!(info.length == 2 && byte_at(c, start + 1, &second) && second == '-'))
            {
                r = append_source(c, out, start + 1, end);
            }
        }
        else if (info.kind == LITRYN_SYNTAX_SPACE && whole)
        {
            r = push_byte(out, ' ');
        }
        else if (info.kind == LITRYN_SYNTAX_NEWLINE && whole)
        {
            r = push_byte(out, '\n');
        }
        else if (info.kind == LITRYN_SYNTAX_PARAGRAPH)
        {
            r = text_to_literal(c, child, from, to, out, fits);
        }
        else if (info.kind == LITRYN_SYNTAX_CONSTRUCT && whole)
        {
            char name[GENERAL_NAME];
            const size_t n = command_name(c, child, name);
            scope sc;
            if (n == 3 && !memcmp(name, "tab", 3))
            {
                r = push_byte(out, '\t');
            }
            else if (n == 4 && !memcmp(name, "verb", 4) && scope_of(c, child, &info, &sc) &&
                     sc.literal)
            {
                /* `\\verb` shows each space, tab and line ending as one space. */
                size_t a = 0;
                size_t b = 0;
                payload_of(c, &sc, &a, &b);
                for (size_t i = a; r == LITRYN_OK && i < b; ++i)
                {
                    unsigned char x = 0;
                    r = !byte_at(c, i, &x)
                            ? LITRYN_ERROR_INVALID_ARGUMENT
                            : push_byte(out, x == '\t' || x == '\n' || x == '\r' ? ' ' : x);
                    if (x == '\r' && byte_at(c, i + 1, &x) && x == '\n')
                    {
                        ++i;
                    }
                }
            }
            else
            {
                *fits = false;
            }
        }
        else
        {
            *fits = false;
        }
    }
    return r;
}

/* A scope's header written again before what it keeps from `at`: a `\\verbatim`'s with its
 * opener's line ending and the indentation of `at`'s line, so its lines keep the indentation
 * they share. */
static litryn_result reopen(const general_context *c, const scope *s, size_t at, litryn_vector *out)
{
    litryn_result r = append_source(c, out, s->start, s->open_end);
    size_t payload = 0;
    size_t unused = 0;
    if (r != LITRYN_OK || s->kind != SCOPE_VERBATIM)
    {
        return r;
    }
    payload_of(c, s, &payload, &unused);
    if (payload == s->open_end)
    {
        return r;
    }
    r = append_source(c, out, s->open_end, payload);
    size_t line = at;
    unsigned char x = 0;
    while (line > payload && byte_at(c, line - 1, &x) && x != '\n' && x != '\r')
    {
        --line;
    }
    size_t ws = line;
    while (ws < at && byte_at(c, ws, &x) && (x == ' ' || x == '\t'))
    {
        ++ws;
    }
    return r == LITRYN_OK ? append_source(c, out, line, ws) : r;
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

/* `at`, or where the first of the objects standing free right before it starts, only blank bytes
 * between: they take no room, so what stands at `at` starts its paragraph where they do. */
static size_t before_free(const general_context *c, size_t at)
{
    const litryn_authored_origin *const free = c->free ? c->free->data : NULL;
    for (size_t i = free ? c->free->length : 0; i > 0; --i)
    {
        const size_t end = free[i - 1].start + free[i - 1].length;
        at = end <= at && blank_between(c, end, at) ? free[i - 1].start : at;
    }
    return at;
}

/* `at`, or the end of the last of the objects standing free right after it, only blank bytes
 * between. */
static size_t after_free(const general_context *c, size_t at)
{
    const litryn_authored_origin *const free = c->free ? c->free->data : NULL;
    for (size_t i = 0; free && i < c->free->length; ++i)
    {
        at = at <= free[i].start && blank_between(c, at, free[i].start)
                 ? free[i].start + free[i].length
                 : at;
    }
    return at;
}

/* Whether [from, to), its line's ending aside, lies in an object standing free. */
static bool in_free(const general_context *c, size_t from, size_t to)
{
    const litryn_authored_origin *const free = c->free ? c->free->data : NULL;
    bool in = false;
    for (size_t i = 0; free && !in && i < c->free->length; ++i)
    {
        const size_t end = free[i].start + free[i].length;
        in = free[i].start <= from && from < end && blank_between(c, end, to);
    }
    return in;
}

/* Whether an object standing free lies in [from, to). */
static bool free_within(const general_context *c, size_t from, size_t to)
{
    const litryn_authored_origin *const free = c->free ? c->free->data : NULL;
    bool within = false;
    for (size_t i = 0; free && !within && i < c->free->length; ++i)
    {
        within = from <= free[i].start && free[i].start + free[i].length <= to;
    }
    return within;
}

/* The objects standing free in [from, to), which a join of the texts round them keeps, one after
 * another without the spacing between them. */
static litryn_result kept_free(const general_context *c, size_t from, size_t to, litryn_vector *out)
{
    const litryn_authored_origin *const free = c->free ? c->free->data : NULL;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && free && i < c->free->length; ++i)
    {
        size_t end = free[i].start + free[i].length;
        unsigned char x = 0;
        if (free[i].start < from || end > to)
        {
            continue;
        }
        while (end > free[i].start && byte_at(c, end - 1, &x) && blank(x))
        {
            --end; /* Its line's ending. */
        }
        r = append_source(c, out, free[i].start, end);
    }
    return r;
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
    for (size_t child = child_reaching(c, body, a); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const size_t start = info.start;
        const size_t end = info.start + info.length;
        if (start >= b)
        {
            break;
        }
        if (end <= a || !info.length)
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
            else if (!cells && sc.kind != SCOPE_INLINE && sc.kind != SCOPE_LITERAL && !sc.caption)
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

/* The deletions clearing the text in [a, b) of a table's cells (clear_cells), in order, into
 * `spans`: spacing at a cell's edge stays, as each deletion loses the blank bytes it starts or
 * ends with beside a kept part (never at a or b), and touching ones merge. INVALID_ARGUMENT:
 * not cleared. */
static litryn_result table_spans(const general_context *c, size_t body, size_t a, size_t b,
                                 litryn_vector *spans, size_t *count)
{
    *count = 0;
    litryn_result r = clear_cells(c, body, a, b, spans);
    if (r != LITRYN_OK)
    {
        return r;
    }
    span *all = spans->data;
    for (size_t i = 0; i < spans->length; ++i)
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
        if (*count && all[*count - 1].end == d.start)
        {
            all[*count - 1].end = d.end;
        }
        else
        {
            all[(*count)++] = d;
        }
    }
    return LITRYN_OK;
}

/* The byte at offset `at` of edits[i]'s insert in g->bytes, or past its end what the document the
 * edits make holds there: later inserts and the source between them; -1 past its end. */
static int planned_byte(const general_context *c, const litryn_general_edit *g, size_t i, size_t at)
{
    const litryn_source_edit *e = g->edits.data;
    const size_t *offsets = g->offsets.data;
    const unsigned char *bytes = g->bytes.data;
    if (at < offsets[i] + e[i].insert_length)
    {
        return bytes[at];
    }
    size_t ahead = at - offsets[i] - e[i].insert_length;
    size_t position = e[i].start + e[i].delete_length;
    for (size_t j = i + 1;;)
    {
        if (j < g->edits.length && e[j].start < position)
        {
            return -1; /* Not disjoint: not planned. */
        }
        if (j < g->edits.length && e[j].start == position)
        {
            if (ahead < e[j].insert_length)
            {
                return bytes[offsets[j] + ahead];
            }
            ahead -= e[j].insert_length;
            position += e[j].delete_length;
            ++j;
            continue;
        }
        const size_t limit = j < g->edits.length ? e[j].start : c->length;
        unsigned char byte = 0;
        if (ahead < limit - position)
        {
            return byte_at(c, position + ahead, &byte) ? byte : -1;
        }
        if (j >= g->edits.length)
        {
            return -1;
        }
        ahead -= limit - position;
        position = limit;
    }
}

/* Drops the name end of each atom the plan wrote where what follows it in the document the edits
 * make would not continue its name (litryn_edit_name_needs_end), the last first so each reads
 * what follows it as written; the bytes after it, the comments' and *caret (in that document)
 * move with it. */
static void end_atoms(const general_context *c, litryn_general_edit *g, size_t *caret)
{
    size_t *atoms = g->atoms.data;
    for (size_t k = 1; k < g->atoms.length; ++k)
    {
        for (size_t m = k; m > 0 && atoms[m] > atoms[m - 1]; --m)
        {
            const size_t swap = atoms[m];
            atoms[m] = atoms[m - 1];
            atoms[m - 1] = swap;
        }
    }
    litryn_source_edit *e = g->edits.data;
    size_t *offsets = g->offsets.data;
    unsigned char *bytes = g->bytes.data;
    const size_t end = sizeof(LITRYN_EDIT_NAME_END) - 1;
    for (size_t k = 0; k < g->atoms.length; ++k)
    {
        const size_t q = atoms[k];
        size_t i = 0;
        while (i < g->edits.length && !(e[i].insert_length && offsets[i] <= q &&
                                        q - offsets[i] + end <= e[i].insert_length))
        {
            ++i;
        }
        if ((k && q == atoms[k - 1]) || i == g->edits.length ||
            memcmp(bytes + q, LITRYN_EDIT_NAME_END, end) != 0)
        {
            continue; /* Its bytes went (a plan written again), or are no edit's. */
        }
        const int next = planned_byte(c, g, i, q + end);
        if (litryn_edit_name_needs_end(next, next != '.' ? -1 : planned_byte(c, g, i, q + end + 1)))
        {
            continue;
        }
        size_t at = e[i].start + (q - offsets[i]);
        for (size_t j = 0; j < i; ++j)
        {
            at += e[j].insert_length - e[j].delete_length;
        }
        memmove(bytes + q, bytes + q + end, g->bytes.length - q - end);
        g->bytes.length -= end;
        e[i].insert_length -= end;
        for (size_t j = 0; j < g->edits.length; ++j)
        {
            offsets[j] -= offsets[j] > q ? end : 0;
        }
        g->comment_start -= g->comment_start > q ? end : 0;
        g->comment_end -= g->comment_end > q ? end : 0;
        *caret = *caret >= at + end ? *caret - end : *caret > at ? at : *caret;
    }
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
    size_t count = 0;
    r = r == LITRYN_OK ? table_spans(c, table->body, a, b, &spans, &count) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&spans);
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    span *all = spans.data;
    litryn_vector *bytes = &g->bytes;
    /* The text typed goes where the range starts: into the first deletion when it starts there. */
    const size_t inserted_at = 0;
    if (length)
    {
        r = append_typed(g, text, length, false, false, pipe);
    }
    else if (line_break)
    {
        r = atom(g, "\\newline");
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
    size_t caret = at + inserted;
    end_atoms(c, g, &caret);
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
                                              .start = caret,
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
    return true;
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
    return true;
}

/* Whether [start, end) is a whole paragraph's text among others of the body [open, close): a
 * blank line or the body's edge on each side, past spaces, and other text in the body. */
static bool whole_paragraph(const general_context *c, size_t open, size_t close, size_t start,
                            size_t end)
{
    size_t left = start;
    size_t right = end;
    return paragraph_left(c, open, start, &left) && paragraph_right(c, close, end, &right) &&
           !(blank_between(c, open, left) && blank_between(c, right, close));
}

static const char *const endings[] = {"\n", "\r\n", "\r"};

/* Where the spaces and line endings before `at` start. */
static size_t blank_start(const general_context *c, size_t at)
{
    unsigned char x = 0;
    while (at && byte_at(c, at - 1, &x) && blank(x))
    {
        --at;
    }
    return at;
}

/* Where the spaces and line endings from `at` end. */
static size_t blank_end(const general_context *c, size_t at)
{
    unsigned char x = 0;
    while (byte_at(c, at, &x) && blank(x))
    {
        ++at;
    }
    return at;
}

/* Whether a comment holds the source at `at`: its start and its end. */
static bool comment_at(const general_context *c, size_t at, size_t comment[2])
{
    bool held = false;
    litryn_syntax_node_info info;
    for (size_t id = child_reaching(c, 0, at + 1);
         id != LITRYN_SYNTAX_NONE && node(c, id, &info) == LITRYN_OK && info.start <= at;
         id = child_reaching(c, id, at + 1))
    {
        if (info.kind == LITRYN_SYNTAX_COMMENT)
        {
            comment[0] = info.start;
            comment[1] = info.start + info.length;
            held = true;
        }
    }
    return held;
}

/* A caret at `at` with no more text of its paragraph after it: where the text before it ends if
 * nothing but comments stands between, whose lines show nothing. */
static size_t text_end(const general_context *c, size_t at)
{
    size_t comment[2];
    size_t end = blank_start(c, at);
    while (end && comment_at(c, end - 1, comment))
    {
        at = end = blank_start(c, comment[0]);
    }
    return at;
}

/* Where the text goes on from `at`: past the comments that stand there. */
static size_t text_start(const general_context *c, size_t at)
{
    size_t comment[2];
    size_t start = blank_end(c, at);
    while (comment_at(c, start, comment))
    {
        at = start = blank_end(c, comment[1]);
    }
    return at;
}

/* A deletion [*a, *b) of all that its line holds takes the line too: with the line ending after it
 * where text or a comment goes on there, or with the one before it at the end of its body, which
 * closes at `close`, and where only a comment stands before it. */
static void blank_line(const general_context *c, size_t close, size_t *a, size_t *b)
{
    unsigned char x = 0;
    size_t left = *a;
    size_t right = *b;
    while (left && byte_at(c, left - 1, &x) && (x == ' ' || x == '\t'))
    {
        --left;
    }
    while (byte_at(c, right, &x) && (x == ' ' || x == '\t'))
    {
        ++right;
    }
    if (!byte_at(c, right, &x) || (x != '\n' && x != '\r') || !left || !byte_at(c, left - 1, &x) ||
        (x != '\n' && x != '\r'))
    {
        return;
    }
    const size_t line = right;
    left -= x == '\n' && left > 1 && byte_at(c, left - 2, &x) && x == '\r' ? 2 : 1;
    const size_t above = left;
    while (left && byte_at(c, left - 1, &x) && (x == ' ' || x == '\t'))
    {
        --left;
    }
    const bool follows = left && byte_at(c, left - 1, &x) && x != '\n' && x != '\r';
    right += byte_at(c, right, &x) && x == '\r' && byte_at(c, right + 1, &x) && x == '\n' ? 2 : 1;
    size_t next = right;
    while (byte_at(c, next, &x) && (x == ' ' || x == '\t'))
    {
        ++next;
    }
    size_t comment[2];
    const bool goes_on = byte_at(c, next, &x) && x != '\n' && x != '\r' && next != close;
    if (goes_on && (follows || comment_at(c, next, comment)))
    {
        *b = right;
    }
    else if (!goes_on && follows && (next == close || comment_at(c, left - 1, comment)))
    {
        *a = above;
        *b = line;
    }
}

/* The plan's edits, in order, with the check's region: the children of the body of the scope
 * pa->at[level - 1] the edits reach, and the caret after them. */
static litryn_result commit_plan(const general_context *c, const scope_path *pa, size_t level,
                                 const planned_edit *edits, size_t count, size_t caret,
                                 litryn_authored_edit_affinity affinity,
                                 litryn_authored_edit_post_kind post_kind, litryn_general_edit *g,
                                 bool *planned)
{
    /* The check's region: the children of the common scope's body the edits reach. */
    const scope *holder = &pa->at[level - 1];
    size_t region_start = 0;
    size_t region_end = 0;
    size_t unused = 0;
    litryn_result r = region_child(c, holder->body, edits[0].start, false, &region_start, &unused);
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
    g->margin = pa->margin;
    g->header_count = level;
    for (size_t i = 0; i < level; ++i)
    {
        g->headers[i][0] = pa->at[i].start;
        g->headers[i][1] = pa->at[i].open_end;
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
    end_atoms(c, g, &caret);
    const litryn_vector *bytes = &g->bytes;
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

/* Delete, Backspace, typing or Enter over a range from a table's cell to text outside that table
 * (EDITING "The general edit"): the cells' text in the range is cleared as between two cells, the
 * table stays, and the text and blocks between it and the other end go without joining a
 * paragraph to the table; what is typed (Enter: a line break in a cell, a paragraph break
 * outside) goes where the range starts. */
static litryn_result plan_across(const general_context *c, const scope_path *pa,
                                 const scope_path *pb, size_t common, size_t a, size_t b,
                                 const unsigned char *text, size_t length, bool split,
                                 const unsigned char *le, size_t le_length, litryn_general_edit *g,
                                 bool *planned)
{
    size_t ta = pa->depth;
    size_t tb = pb->depth;
    for (size_t k = common; k < pa->depth && ta == pa->depth; ++k)
    {
        ta = pa->at[k].kind == SCOPE_TABLE ? k : ta;
    }
    for (size_t k = common; k < pb->depth && tb == pb->depth; ++k)
    {
        tb = pb->at[k].kind == SCOPE_TABLE ? k : tb;
    }
    const bool in_a = ta < pa->depth;
    const bool in_b = tb < pb->depth;
    if (!in_a && !in_b)
    {
        return LITRYN_OK;
    }
    /* Every scope closed or opened again outside the tables has its closer written, and none is
     * literal text, which could not take what it would hold. */
    for (size_t i = common; i < ta; ++i)
    {
        if (pa->at[i].close_start == pa->at[i].end || pa->at[i].kind == SCOPE_VERBATIM ||
            pa->at[i].kind == SCOPE_ROW || pa->at[i].kind == SCOPE_CELL)
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = common; i < tb; ++i)
    {
        if (pb->at[i].close_start == pb->at[i].end || pb->at[i].kind == SCOPE_VERBATIM ||
            pb->at[i].kind == SCOPE_ROW || pb->at[i].kind == SCOPE_CELL)
        {
            return LITRYN_OK;
        }
    }
    const scope *table_a = in_a ? &pa->at[ta] : NULL;
    const scope *table_b = in_b ? &pb->at[tb] : NULL;
    litryn_vector spans_a = {0};
    litryn_vector spans_b = {0};
    litryn_vector plan = {0};
    litryn_result r = litryn_vector_init(&spans_a, c->allocator, sizeof(span), _Alignof(span));
    r = r == LITRYN_OK ? litryn_vector_init(&spans_b, c->allocator, sizeof(span), _Alignof(span))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&plan, c->allocator, sizeof(planned_edit), _Alignof(planned_edit))
            : r;
    size_t count_a = 0;
    size_t count_b = 0;
    if (r == LITRYN_OK && in_a)
    {
        r = table_spans(c, table_a->body, a, table_a->close_start, &spans_a, &count_a);
    }
    if (r == LITRYN_OK && in_b)
    {
        r = table_spans(c, table_b->body, table_b->open_end, b, &spans_b, &count_b);
    }
    litryn_vector *bytes = &g->bytes;
    const bool pipe = in_a && pa->at[pa->depth - 1].kind == SCOPE_ROW;
    /* What is typed into a cell where the range starts: [0, typed). */
    if (r == LITRYN_OK && in_a && length)
    {
        r = append_typed(g, text, length, false, false, pipe);
    }
    else if (r == LITRYN_OK && in_a && split)
    {
        r = atom(g, "\\newline");
    }
    const size_t typed = bytes->length;
    /* The bytes outside the tables: what is typed there, the start's scopes closed, the kept
     * comments, a paragraph break, the end's scopes opened again. */
    const bool closers = ta > common;
    const bool headers = tb > common;
    const size_t outer_start = in_a ? table_a->end : a;
    const size_t outer_end = in_b ? table_b->start : b;
    size_t x = in_a && !closers ? skip_blank(c, outer_start, outer_end) : outer_start;
    size_t y = outer_end;
    unsigned char byte = 0;
    while (in_b && !headers && y > x && byte_at(c, y - 1, &byte) && blank(byte))
    {
        --y;
    }
    const size_t outer = bytes->length;
    size_t caret = 0;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_edit_post_kind post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    if (r == LITRYN_OK && !in_a && length)
    {
        const bool left = a && byte_at(c, a - 1, &byte) && (byte == ' ' || byte == '\t');
        r = append_typed(g, text, length, left, false, false);
    }
    caret = x + (bytes->length - outer);
    for (size_t i = ta; r == LITRYN_OK && i > common; --i)
    {
        r = append_source(c, bytes, pa->at[i - 1].close_start, pa->at[i - 1].end);
    }
    if (r == LITRYN_OK && !in_a && split)
    {
        /* Enter: a paragraph break where the range starts, its rest an empty paragraph. */
        for (int k = 0; r == LITRYN_OK && k < 2; ++k)
        {
            r = append(bytes, le, le_length);
        }
        caret = x + (bytes->length - outer);
        r = r == LITRYN_OK ? atom(g, "\\blankline") : r;
        affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        post_kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    g->comment_start = bytes->length;
    r = r == LITRYN_OK && x < y
            ? kept_comments(c, pa->at[common - 1].body, x, y, bytes, le, le_length)
            : r;
    g->comment_end = bytes->length;
    const bool comments = g->comment_end != g->comment_start;
    const bool content_left = closers || !in_a || comments || (!in_a && split);
    const bool content_right = headers || !in_b;
    for (int k = 0; r == LITRYN_OK && content_left && content_right && k < 2; ++k)
    {
        r = append(bytes, le, le_length);
    }
    for (size_t i = common; r == LITRYN_OK && i < tb; ++i)
    {
        r = append_source(c, bytes, pb->at[i].start, pb->at[i].open_end);
    }
    /* The edits in order: the first table's cells (the typed text where the range starts), the
     * text between, the last table's cells. */
    const span *first = spans_a.data;
    const size_t at = in_a && count_a && first[0].start < a ? first[0].start : a;
    const bool carried = in_a && count_a && first[0].start == at;
    if (r == LITRYN_OK && in_a && typed && !carried)
    {
        const planned_edit lone = {at, at, 0, typed};
        r = litryn_vector_push(&plan, &lone, sizeof(lone));
    }
    for (size_t i = 0; r == LITRYN_OK && i < count_a; ++i)
    {
        const planned_edit e = {first[i].start, first[i].end, 0, i == 0 && carried ? typed : 0};
        r = litryn_vector_push(&plan, &e, sizeof(e));
    }
    if (r == LITRYN_OK && (x < y || bytes->length > outer))
    {
        const planned_edit e = {x, y, outer, bytes->length - outer};
        r = litryn_vector_push(&plan, &e, sizeof(e));
    }
    const span *last = spans_b.data;
    for (size_t i = 0; r == LITRYN_OK && i < count_b; ++i)
    {
        const planned_edit e = {last[i].start, last[i].end, 0, 0};
        r = litryn_vector_push(&plan, &e, sizeof(e));
    }
    if (in_a)
    {
        caret = at + typed;
        affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    }
    if (r == LITRYN_OK && plan.length)
    {
        r = commit_plan(c, pa, common, plan.data, plan.length, caret, affinity, post_kind, g,
                        planned);
    }
    litryn_vector_destroy(&plan);
    litryn_vector_destroy(&spans_b);
    litryn_vector_destroy(&spans_a);
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}

/* Where the line of `s`'s closer starts, its line ending with it, or the closer where text stands
 * on its line: a body written on lines of its own closes on one. */
static size_t closer_line(const general_context *c, const scope *s)
{
    size_t line = s->close_start;
    unsigned char x = 0;
    while (line > s->open_end && byte_at(c, line - 1, &x) && (x == ' ' || x == '\t'))
    {
        --line;
    }
    if (s->kind != SCOPE_BLOCK || s->literal || line == s->open_end || !byte_at(c, line - 1, &x) ||
        !blank(x))
    {
        return s->close_start;
    }
    const bool feed = x == '\n';
    --line;
    return line - (feed && line > s->open_end && byte_at(c, line - 1, &x) && x == '\r');
}

/* Where the text of `s` starts on the line after its opener, or the opener's end where text stands
 * on its line. */
static size_t opener_line(const general_context *c, const scope *s)
{
    size_t text = s->open_end;
    bool line = false;
    unsigned char x = 0;
    while (text < s->close_start && byte_at(c, text, &x) && blank(x))
    {
        line = line || x == '\n' || x == '\r';
        ++text;
    }
    return s->kind == SCOPE_BLOCK && !s->literal && line ? text : s->open_end;
}

/* The scope `s` closed after what it keeps, or opened again before it, a respelled `\\verb` with
 * its new delimiters; `line`, with the line ending that sets its closer or its text on a line of
 * its own. */
static litryn_result close_scope(const general_context *c, const scope *s,
                                 const respelling *spelled, bool line, litryn_vector *out)
{
    return spelled ? literal_delimiter(out, ']', spelled->level)
                   : append_source(c, out, line ? closer_line(c, s) : s->close_start, s->end);
}

static litryn_result open_scope(const general_context *c, const scope *s, const respelling *spelled,
                                bool line, litryn_vector *out)
{
    const size_t end = spelled ? spelled->open : line ? opener_line(c, s) : s->open_end;
    const litryn_result r = append_source(c, out, s->start, end);
    return r == LITRYN_OK && spelled ? literal_delimiter(out, '[', spelled->level) : r;
}

/* How the innermost scope of `path` is spelled round the text it keeps, [from, to) and `typed`:
 * *out is NULL when as it is written. */
static litryn_result kept_spelling(const general_context *c, const scope_path *path, size_t common,
                                   size_t from, size_t to, const unsigned char *typed,
                                   size_t length, respelling *spelled, const respelling **out)
{
    *out = NULL;
    if (path->depth <= common || path->at[path->depth - 1].kind != SCOPE_LITERAL)
    {
        return LITRYN_OK;
    }
    const scope *s = &path->at[path->depth - 1];
    size_t payload = 0;
    size_t payload_end = 0;
    payload_of(c, s, &payload, &payload_end);
    litryn_vector text = {0};
    litryn_result r = litryn_vector_init(&text, c->allocator, 1, 1);
    from = from > payload ? from : payload;
    to = to < payload_end ? to : payload_end;
    r = r == LITRYN_OK && from < to ? append_source(c, &text, from, to) : r;
    r = r == LITRYN_OK && length ? append(&text, typed, length) : r;
    r = r == LITRYN_OK ? literal_respelled(c, s, text.data, text.length, spelled) : r;
    litryn_vector_destroy(&text);
    *out = r == LITRYN_OK && spelled->needed ? spelled : NULL;
    return r;
}

/* `apart`: a deletion or typing whose two ends' paragraphs cannot join (literal text taking
 * what it cannot hold) leaves them apart, as Enter does, the typed text at the first's end. */
static litryn_result plan_edits(const general_context *c, size_t a, size_t b,
                                const unsigned char *text, size_t length,
                                litryn_general_edit_kind kind,
                                litryn_authored_edit_line_ending ending, bool apart,
                                litryn_general_edit *g, bool *planned)
{
    *planned = false;
    const size_t a0 = a;
    const size_t b0 = b;
    /* A typed line feed is a line break, written `\newline` (Shift+Enter); a carriage return
     * is no typed text. */
    for (size_t i = 0; i < length; ++i)
    {
        if (text[i] == '\r')
        {
            return LITRYN_OK;
        }
    }
    scope_path pa;
    scope_path pb;
    litryn_result r = path_of(c, a, &pa);
    /* The objects standing free at a paragraph's end stay with it: Enter there is the one after
     * them. */
    if (r == LITRYN_OK && !pa.overflow && kind == LITRYN_GENERAL_EDIT_SPLIT && a == b)
    {
        size_t depth = pa.depth;
        size_t past = a;
        for (; depth > 1 && pa.at[depth - 1].kind == SCOPE_INLINE &&
               past == pa.at[depth - 1].close_start;
             --depth)
        {
            past = pa.at[depth - 1].end;
        }
        const size_t end = after_free(c, past);
        if (depth && end > past && paragraph_right(c, pa.at[depth - 1].close_start, end, &past))
        {
            a = b = past;
            r = path_of(c, a, &pa);
        }
    }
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
    /* A range leaving a `\\verbatim` starts no later than its shown text's end: the closer's own
     * line, which it does not show, stays the closer's. */
    if (common < pa.depth && pa.at[pa.depth - 1].kind == SCOPE_VERBATIM)
    {
        size_t payload = 0;
        size_t payload_end = 0;
        size_t shown_end = 0;
        payload_of(c, &pa.at[pa.depth - 1], &payload, &payload_end);
        (void)verbatim_indent(c, payload, payload_end, &shown_end);
        if (payload <= shown_end && shown_end < a && a <= pa.at[pa.depth - 1].close_start)
        {
            a = shown_end;
        }
    }
    /* A wrapper or `\\verb` whose whole text a deletion takes goes with it, and a `\\verb` whose
     * whole text Enter breaks. */
    while (!length && common > 1 &&
           (kind == LITRYN_GENERAL_EDIT_REPLACE || (kind == LITRYN_GENERAL_EDIT_SPLIT && a < b &&
                                                    pa.at[common - 1].kind == SCOPE_LITERAL)) &&
           common == pa.depth && common == pb.depth &&
           (pa.at[common - 1].kind == SCOPE_INLINE || pa.at[common - 1].kind == SCOPE_LITERAL) &&
           a == pa.at[common - 1].open_end && b == pa.at[common - 1].close_start &&
           pa.at[common - 1].close_start != pa.at[common - 1].end)
    {
        a = pa.at[common - 1].start;
        b = pa.at[common - 1].end;
        --common;
        pa.depth = pb.depth = common;
    }
    /* A deletion leaving its line blank takes the line where the text goes on after it, which a
     * blank line would part, and beside a comment's line. */
    if (kind == LITRYN_GENERAL_EDIT_REPLACE && !length && a < b)
    {
        const size_t range[2] = {a, b};
        blank_line(c, pb.at[pb.depth - 1].close_start, &a, &b);
        r = a != range[0] ? path_of(c, a, &pa) : r;
        r = r == LITRYN_OK && b != range[1] ? path_of(c, b, &pb) : r;
        if (r != LITRYN_OK || pa.overflow || pb.overflow)
        {
            return r;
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
        g->margin = pa.margin;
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
    if (common > 1 && pa.at[common - 1].kind == SCOPE_VERBATIM && !pa.at[common - 1].maths &&
        !length && kind == LITRYN_GENERAL_EDIT_REPLACE &&
        blank_between(c, pa.at[common - 1].open_end, a) &&
        blank_between(c, b, pa.at[common - 1].close_start))
    {
        /* A `\\verbatim` left with no text goes, an empty paragraph in its place. */
        const size_t offset = g->bytes.length;
        r = atom(g, "\\blankline");
        const planned_edit gone = {pa.at[common - 1].start, pa.at[common - 1].end, offset,
                                   g->bytes.length - offset};
        return r == LITRYN_OK ? commit_plan(c, &pa, common - 1, &gone, 1, gone.start,
                                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                            LITRYN_AUTHORED_EDIT_POST_BLANKLINE, g, planned)
                              : r;
    }
    /* Both ends in one declaration's text, one literal body holding both ends left to its own
     * edits; maths takes no text. */
    if (!common || pa.at[common - 1].kind == SCOPE_ROW || pa.at[common - 1].kind == SCOPE_TABLE ||
        pa.at[common - 1].literal)
    {
        return LITRYN_OK;
    }
    if (any_kind(&pa, common, SCOPE_TABLE, SCOPE_ROW, SCOPE_CELL) ||
        any_kind(&pb, common, SCOPE_TABLE, SCOPE_ROW, SCOPE_CELL))
    {
        return plan_across(
            c, &pa, &pb, common, a, b, text, length, kind == LITRYN_GENERAL_EDIT_SPLIT,
            (const unsigned char *)endings[ending], strlen(endings[ending]), g, planned);
    }
    for (size_t i = common; i < pa.depth || i < pb.depth; ++i)
    {
        if ((i < pa.depth && pa.at[i].maths) || (i < pb.depth && pb.at[i].maths))
        {
            return LITRYN_OK;
        }
    }
    /* Each side's scopes below the common ones: blocks first, then inline wrappers. */
    size_t a_blocks = common;
    size_t b_blocks = common;
    while (a_blocks < pa.depth &&
           (pa.at[a_blocks].kind == SCOPE_BLOCK || pa.at[a_blocks].kind == SCOPE_VERBATIM))
    {
        ++a_blocks;
    }
    while (b_blocks < pb.depth &&
           (pb.at[b_blocks].kind == SCOPE_BLOCK || pb.at[b_blocks].kind == SCOPE_VERBATIM))
    {
        ++b_blocks;
    }
    for (size_t i = a_blocks; i < pa.depth; ++i)
    {
        if (pa.at[i].kind == SCOPE_BLOCK || pa.at[i].kind == SCOPE_VERBATIM)
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = b_blocks; i < pb.depth; ++i)
    {
        if (pb.at[i].kind == SCOPE_BLOCK || pb.at[i].kind == SCOPE_VERBATIM)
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
    planned_edit edits[4];
    size_t count = 0;
    size_t caret = 0;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_edit_post_kind post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    /* The innermost scope the typed text lands in: a literal body takes it as written, a bare
     * row's body escapes a `|`. */
    const scope_kind landing = pa.depth ? pa.at[pa.depth - 1].kind : SCOPE_BLOCK;
    /* A literal block the joined text comes into, other than `\\verbatim`'s, is written as an
     * ordinary body (`\\heading[[…]]` as `\\heading{…}`), as the text joining it may hold
     * anything; `\\verbatim` takes literal text alone. */
    const bool promote = !apart && kind == LITRYN_GENERAL_EDIT_REPLACE && a_blocks > common &&
                         pa.at[a_blocks - 1].literal && pa.at[a_blocks - 1].kind != SCOPE_VERBATIM;
    const bool literal_landing = pa.depth && pa.at[pa.depth - 1].literal && !promote;
    if (literal_landing && length && !literal_fits(c, &pa.at[pa.depth - 1], text, length))
    {
        return LITRYN_OK;
    }
    respelling left_spelling, right_spelling;
    const respelling *left_spelled = NULL, *right_spelled = NULL;
    r = kept_spelling(c, &pa, common, 0, a, text, literal_landing ? length : 0, &left_spelling,
                      &left_spelled);
    r = r == LITRYN_OK
            ? kept_spelling(c, &pb, common, b, SIZE_MAX, NULL, 0, &right_spelling, &right_spelled)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The scopes the edit's paragraphs stand in. */
    size_t level = common;
    if (kind == LITRYN_GENERAL_EDIT_SPLIT || apart)
    {
        /* What the selection holds goes; each end keeps its scopes: the earlier's closed, the
         * later's opened again, a paragraph break between. A wrapper, heading or item holding
         * both ends is split too, an item's rest the next item. */
        while (!apart && level > 1 &&
               (pa.at[level - 1].kind == SCOPE_INLINE || pa.at[level - 1].single ||
                pa.at[level - 1].item))
        {
            --level;
        }
        for (size_t k = 0; !apart && k < pa.depth; ++k)
        {
            if (!pa.at[k].caption)
            {
                continue;
            }
            /* A caption keeps text: a split leaving none before it is not rewritten. */
            size_t from = a;
            size_t unused = 0;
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
            /* A caption holds one paragraph: Enter in it ends the caption and its figure or table
             * there, and the caption's rest is a paragraph after it (EDITING "The general edit").
             * The caption stands last in it. */
            const scope *caption = &pa.at[k];
            const scope *figure = k >= 2 ? &pa.at[k - 1] : NULL;
            if (!figure || (figure->kind != SCOPE_BLOCK && figure->kind != SCOPE_TABLE) ||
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
                r = close_scope(c, &pa.at[i - 1], i == pa.depth ? left_spelled : NULL, true, bytes);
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
                r = atom(g, "\\blankline");
            }
            for (size_t i = k + 1; r == LITRYN_OK && !empty_end && i < pb.depth; ++i)
            {
                r = open_scope(c, &pb.at[i], i + 1 == pb.depth ? right_spelled : NULL, true, bytes);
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
            size_t from = a;
            size_t to = b;
            size_t unused = 0;
            bool empty_start = !item && !apart;
            for (size_t i = pa.depth; empty_start && i > level; --i)
            {
                empty_start = blank_between(c, pa.at[i - 1].open_end, from);
                from = pa.at[i - 1].start;
            }
            empty_start =
                empty_start && paragraph_left(c, holder->open_end, before_free(c, from), &unused);
            /* An item keeping only objects standing free keeps a line for its text. */
            const bool line = item && !length && before_free(c, a) < a &&
                              blank_between(c, pa.at[level].open_end, before_free(c, a));
            bool empty_end = !item && !apart;
            for (size_t i = pb.depth; empty_end && i > level; --i)
            {
                empty_end = blank_between(c, to, pb.at[i - 1].close_start);
                to = pb.at[i - 1].end;
            }
            empty_end = empty_end && paragraph_right(c, holder->close_start, to, &unused);
            planned_edit e = {empty_start ? from : a, empty_end ? to : b, bytes->length, 0};
            if (empty_start || line)
            {
                r = atom(g, "\\blankline");
            }
            if (apart && length)
            {
                r = literal_landing
                        ? append(bytes, text, length)
                        : append_typed(g, text, length, false, false, landing == SCOPE_ROW);
            }
            const size_t typed = bytes->length - e.offset;
            for (size_t i = pa.depth; r == LITRYN_OK && !empty_start && i > level; --i)
            {
                r = close_scope(c, &pa.at[i - 1], i == pa.depth ? left_spelled : NULL, true, bytes);
            }
            /* Comments the selection held stay, at the earlier half's end. */
            g->comment_start = bytes->length;
            r = r == LITRYN_OK
                    ? kept_comments(c, pa.at[common - 1].body, e.start, e.end, bytes, le, le_length)
                    : r;
            g->comment_end = bytes->length;
            /* Items stand apart as this one stands from what is before it, a line where nothing
             * is between, paragraphs a blank line. */
            size_t gap = item ? pa.at[level].start : 0;
            for (unsigned char x = 0;
                 item && gap > holder->open_end && byte_at(c, gap - 1, &x) && blank(x);)
            {
                --gap;
            }
            const bool apart_as = item && gap < pa.at[level].start;
            r = r == LITRYN_OK && apart_as ? append_source(c, bytes, gap, pa.at[level].start) : r;
            for (int k = apart_as ? 2 : item ? 1 : 0; r == LITRYN_OK && k < 2; ++k)
            {
                r = append(bytes, le, le_length);
            }
            const size_t rest = bytes->length - e.offset;
            if (empty_end && r == LITRYN_OK)
            {
                r = atom(g, "\\blankline");
            }
            for (size_t i = level; r == LITRYN_OK && !empty_end && i < pb.depth; ++i)
            {
                r = i < common && pb.at[i].single ? heading_header(c, pb.at[i].node, bytes)
                    : i + 1 == pb.depth && right_spelled
                        ? open_scope(c, &pb.at[i], right_spelled, true, bytes)
                        : reopen(c, &pb.at[i], b, bytes);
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
            if (apart)
            {
                caret = e.start + typed; /* Where the first half ends, after what is typed. */
                affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
            }
        }
    }
    else
    {
        /* A wrapper the selection empties goes with its header: the kept start's when nothing is
         * typed into it, the kept end's when it keeps none of its text. */
        size_t start = a;
        size_t end = b;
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
        const bool keeps = free_within(c, start, end);
        unsigned char ahead = 0;
        if (keeps && (literal_landing || (b_inline == b_blocks && byte_at(c, end, &ahead) &&
                                          (ahead == '[' || ahead == '{' || ahead == '('))))
        {
            return LITRYN_OK; /* Literal text holds no object, and one's call would take these. */
        }
        /* What follows the typed text: a closer, an object kept, an opener or the source. */
        unsigned char next = 0;
        unsigned char follow = 0;
        const bool more = a_inline > a_blocks || keeps || b_inline > b_blocks;
        if (a_inline > a_blocks)
        {
            follow = '}';
        }
        else if (keeps || b_inline > b_blocks)
        {
            follow = '\\';
        }
        else
        {
            (void)byte_at(c, end, &follow);
        }
        next = length ? text[0] : follow;
        unsigned char previous = 0;
        if (!literal_landing && length && text[0] == '[' && start &&
            byte_at(c, start - 1, &previous) &&
            (previous == '}' || previous == ')' || previous == ']'))
        {
            return LITRYN_OK; /* A construct before would take a literal opener as its body. */
        }
        /* What follows the first byte: the typed text's second, or what follows it. */
        unsigned char second = 0;
        const int beyond = length > 1                     ? text[1]
                           : length == 1                  ? follow
                           : more                         ? -1
                           : byte_at(c, end + 1, &second) ? second
                                                          : -1;
        unsigned char dot = 0;
        if (!literal_landing && bare_command_before(c, start) &&
            litryn_edit_name_needs_end(next, beyond))
        {
            r = append(bytes, LITRYN_EDIT_NAME_END, sizeof(LITRYN_EDIT_NAME_END) - 1);
        }
        else if (!literal_landing && start > 1 && byte_at(c, start - 1, &dot) && dot == '.' &&
                 bare_command_before(c, start - 1) && ((next | 32) >= 'a' && (next | 32) <= 'z'))
        {
            /* A letter after a dot after a bare name would make one qualified name of them
             * (`\\tab.x`): the name ends before the dot, which the edit takes in. */
            r = append(bytes, LITRYN_EDIT_NAME_END ".", sizeof(LITRYN_EDIT_NAME_END));
            e.start = start - 1;
        }
        if (r == LITRYN_OK && length)
        {
            unsigned char before = 0;
            unsigned char after = 0;
            const bool left =
                start && byte_at(c, start - 1, &before) && (before == ' ' || before == '\t');
            const bool right = !more && byte_at(c, end, &after) && (after == ' ' || after == '\t');
            if (literal_landing)
            {
                r = append(bytes, text, length); /* As written: literal_fits checked it. */
            }
            else
            {
                /* Spaces written beside a typed line break would end or start a line, where
                 * they show nothing: written `\space`, as typing writes them. */
                unsigned char x = 0;
                size_t lead = 0;
                size_t trail = 0;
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
                    r = append_typed(g, " ", 1, false, true, false);
                }
                r = r == LITRYN_OK ? append_typed(g, text, length, left && !lead, right && !trail,
                                                  landing == SCOPE_ROW)
                                   : r;
                caret = e.start + (bytes->length - e.offset);
                for (size_t i = 0; r == LITRYN_OK && i < trail; ++i)
                {
                    r = append_typed(g, " ", 1, true, false, false);
                }
            }
        }
        if (!length || literal_landing)
        {
            size_t unused_right = 0;
            caret = e.start + (bytes->length - e.offset);
            if (bytes->length == e.offset)
            {
                caret = paragraph_right(c, pb.at[pb.depth - 1].close_start, e.end, &unused_right)
                            ? text_end(c, caret)
                            : caret + (text_start(c, e.end) - e.end);
            }
        }
        const bool kept_start = length || (start > 0 && byte_at(c, start - 1, &next) &&
                                           next != '{' && next != '\n' && next != '\r');
        affinity =
            kept_start ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        for (size_t i = a_inline; r == LITRYN_OK && i > a_blocks; --i)
        {
            r = close_scope(c, &pa.at[i - 1], i == pa.depth ? left_spelled : NULL, true, bytes);
        }
        r = r == LITRYN_OK ? kept_free(c, start, end, bytes) : r;
        for (size_t i = b_blocks; r == LITRYN_OK && i < b_inline; ++i)
        {
            r = open_scope(c, &pb.at[i], i + 1 == pb.depth ? right_spelled : NULL, true, bytes);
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
             * "Clearing"); a body's only text leaves its braces empty, as it does a block's. */
            const scope *holder = &pa.at[common - 1];
            if (!length && e.length == 0 && (common == 1 || holder->line) &&
                blank_between(c, holder->open_end, start) &&
                blank_between(c, end, holder->close_start))
            {
                /* All its text deleted, a story's or a block's braces stay empty: the line its
                 * caret stands on (LANGUAGE "Empty blocks"). */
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
                r = atom(g, "\\blankline");
                if (r != LITRYN_OK)
                {
                    return r;
                }
                e.length = bytes->length - e.offset;
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post_kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            }
            edits[count++] = e;
        }
        else
        {
            const scope *inner = b_blocks > common ? &pb.at[b_blocks - 1] : &pb.at[common - 1];
            size_t joined = 0;
            if (inner->literal)
            {
                size_t unused_start = 0;
                payload_of(c, inner, &unused_start,
                           &joined); /* Its literal text is one paragraph. */
            }
            else
            {
                r = paragraph_end(c, inner->body, b, &joined);
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            size_t lined = joined;
            unsigned char trail = 0;
            for (; !inner->literal && lined > end && byte_at(c, lined - 1, &trail) && blank(trail);
                 --lined)
            {
                joined = trail == '\n' || trail == '\r' ? lined - 1 : joined;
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
            /* The text the join moves, [e.end, joined), written for the body it comes into:
             * literal text as text, text as `\\verbatim`'s literal text when it is text alone. */
            const scope *into = a_blocks > common ? &pa.at[a_blocks - 1] : NULL;
            const bool into_literal = into && into->literal && !promote;
            const size_t moved = e.end < joined ? e.end : joined;
            litryn_vector converted = {0};
            r = litryn_vector_init(&converted, c->allocator, 1, 1);
            bool fits = true;
            if (r == LITRYN_OK && into_literal)
            {
                fits = inner->literal || pb.depth == b_blocks;
                r = !fits ? LITRYN_OK
                    : inner->literal
                        ? append_source(c, &converted, moved, joined)
                        : text_to_literal(c, inner->body, moved, joined, &converted, &fits);
                fits = fits && literal_fits(c, into, converted.data, converted.length);
            }
            else if (r == LITRYN_OK && inner->literal)
            {
                unsigned char x = 0;
                const unsigned char *own = (const unsigned char *)bytes->data + e.offset;
                const bool left = e.length ? own[e.length - 1] == ' '
                                           : e.start && byte_at(c, e.start - 1, &x) && x == ' ';
                size_t line = e.start;
                while (!e.length && !promote && line && byte_at(c, line - 1, &x) &&
                       (x == ' ' || x == '\t'))
                {
                    --line;
                }
                const bool line_start =
                    !e.length && !promote &&
                    (!line || (byte_at(c, line - 1, &x) && (x == '\n' || x == '\r')));
                r = literal_to_text(c, inner, moved, joined, left, false, line_start, &converted);
            }
            fits = fits && !(into_literal && keeps);
            if (r != LITRYN_OK || !fits)
            {
                litryn_vector_destroy(&converted);
                if (r != LITRYN_OK || keeps)
                {
                    return r; /* Apart, they would leave the object in neither. */
                }
                /* Literal text cannot take it: the two paragraphs stay apart. */
                bytes->length = 0;
                g->atoms.length = 0;
                g->comment_start = g->comment_end = 0;
                return plan_edits(c, a0, b0, text, length, kind, ending, true, g, planned);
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
                r = promote && i == a_blocks
                        ? append(bytes, "}", 1)
                        : close_scope(c, &pa.at[i - 1], i == pa.depth ? left_spelled : NULL, true,
                                      bytes);
            }
            g->comment_start = bytes->length;
            move_atoms(g, at_offset, SIZE_MAX, g->comment_start - at_offset);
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
                r = open_scope(c, &pb.at[i], i + 1 == pb.depth ? right_spelled : NULL, true, bytes);
            }
            planned_edit closing = {joined, to, at_offset, bytes->length - at_offset};
            const bool convert = into_literal || inner->literal;
            if ((promote || convert) && (left_spelled || right_spelled))
            {
                litryn_vector_destroy(&converted);
                return r; /* Its text moves into another body: not planned. */
            }
            if (r == LITRYN_OK && (promote || convert))
            {
                /* One edit from the promoted body's opener, or the kept start, to the closing:
                 * its literal text before the kept start as text, the moved text converted. */
                size_t opener = e.start;
                litryn_vector whole = {0};
                r = litryn_vector_init(&whole, c->allocator, 1, 1);
                if (r == LITRYN_OK && promote)
                {
                    litryn_syntax_node_info body;
                    size_t literal_start = 0;
                    size_t unused_end = 0;
                    payload_of(c, &pa.at[a_blocks - 1], &literal_start, &unused_end);
                    r = node(c, pa.at[a_blocks - 1].body, &body);
                    opener = body.start;
                    r = r == LITRYN_OK ? append(&whole, "{", 1) : r;
                    r = r == LITRYN_OK && literal_start < e.start
                            ? literal_to_text(c, &pa.at[a_blocks - 1], literal_start, e.start,
                                              false, false, false, &whole)
                            : r;
                }
                const size_t prefix = whole.length;
                r = r == LITRYN_OK ? append(&whole, (const unsigned char *)bytes->data + e.offset,
                                            at_offset - e.offset)
                                   : r;
                const size_t middle = whole.length;
                r = r != LITRYN_OK ? r
                    : convert      ? append(&whole, converted.data, converted.length)
                                   : append_source(c, &whole, moved, joined);
                const size_t middle_end = whole.length;
                r = r == LITRYN_OK ? append(&whole, (const unsigned char *)bytes->data + at_offset,
                                            bytes->length - at_offset)
                                   : r;
                const size_t shift = whole.length - (bytes->length - e.offset);
                /* The atoms written before move with their bytes; literal text written as text
                 * holds new ones. */
                move_atoms(g, at_offset, SIZE_MAX, middle_end - middle);
                move_atoms(g, e.offset, SIZE_MAX, prefix);
                bytes->length = e.offset;
                r = r == LITRYN_OK ? append(bytes, whole.data, whole.length) : r;
                litryn_vector_destroy(&whole);
                r = r == LITRYN_OK && promote ? written(g, e.offset + 1, e.offset + prefix) : r;
                r = r == LITRYN_OK && convert && !into_literal
                        ? written(g, e.offset + middle, e.offset + middle_end)
                        : r;
                g->comment_start += shift;
                g->comment_end += shift;
                caret = caret - e.start + opener + prefix;
                e = (planned_edit){opener, to, e.offset, bytes->length - e.offset};
                closing = (planned_edit){to, to, bytes->length, 0};
            }
            litryn_vector_destroy(&converted);
            if (r != LITRYN_OK)
            {
                return r;
            }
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
    /* A respelled `\\verb`'s other delimiter, before what the edit writes or after it. */
    if (left_spelled)
    {
        const size_t offset = bytes->length;
        const size_t open_end = pa.at[pa.depth - 1].open_end;
        r = literal_delimiter(bytes, '[', left_spelled->level);
        memmove(edits + 1, edits, count * sizeof(*edits));
        edits[0] = (planned_edit){left_spelled->open, open_end, offset, bytes->length - offset};
        caret = caret + edits[0].length - (open_end - left_spelled->open);
        ++count;
    }
    if (r == LITRYN_OK && right_spelled)
    {
        const size_t offset = bytes->length;
        const size_t after = left_spelled ? 2 : 1;
        r = literal_delimiter(bytes, ']', right_spelled->level);
        memmove(edits + after + 1, edits + after, (count - after) * sizeof(*edits));
        edits[after] = (planned_edit){pb.at[pb.depth - 1].close_start, right_spelled->close_end,
                                      offset, bytes->length - offset};
        ++count;
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    return commit_plan(c, &pa, level, edits, count, caret, affinity, post_kind, g, planned);
}

/* The byte at `at` of the document the plan's edits make; false past its end. */
static bool result_byte(const general_context *c, const litryn_general_edit *g, size_t at,
                        unsigned char *out)
{
    const litryn_source_edit *e = g->edits.data;
    size_t position = 0; /* In the source, `at` counted from there. */
    for (size_t i = 0; i < g->edits.length; ++i)
    {
        if (at < e[i].start - position)
        {
            break;
        }
        at -= e[i].start - position;
        if (at < e[i].insert_length)
        {
            *out = ((const unsigned char *)e[i].insert)[at];
            return true;
        }
        at -= e[i].insert_length;
        position = e[i].start + e[i].delete_length;
    }
    return byte_at(c, position + at, out);
}

/* Spaces a deletion's caret would follow at the end of its line, or of its cell in a bare row,
 * show nothing: it stands before them. */
static litryn_result shown_caret(const general_context *c, size_t start, litryn_general_edit *g)
{
    if (g->post.kind != LITRYN_AUTHORED_EDIT_POST_TEXT || g->post.length)
    {
        return LITRYN_OK;
    }
    scope_path path;
    const litryn_result r = path_of(c, start, &path);
    if (r != LITRYN_OK || (path.depth && path.at[path.depth - 1].literal))
    {
        return r;
    }
    const bool row = path.depth && path.at[path.depth - 1].kind == SCOPE_ROW;
    unsigned char x = 0;
    size_t back = g->post.start;
    size_t ahead = g->post.start;
    while (back && result_byte(c, g, back - 1, &x) && (x == ' ' || x == '\t'))
    {
        --back;
    }
    while (result_byte(c, g, ahead, &x) && (x == ' ' || x == '\t'))
    {
        ++ahead;
    }
    if (back < g->post.start && result_byte(c, g, ahead, &x) &&
        (x == '\n' || x == '\r' || x == '}' || (row && x == '|')))
    {
        g->post.start = back;
        g->post.start_affinity = g->post.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
    return LITRYN_OK;
}

/* An empty plan; *out, when not NULL, is the caller's to destroy whatever the result. */
static litryn_result create(litryn_allocator allocator, const litryn_source *source,
                            litryn_u64 revision, litryn_general_edit **out)
{
    litryn_general_edit *g = NULL;
    litryn_result r =
        litryn_allocate(allocator, sizeof(*g), _Alignof(litryn_general_edit), (void **)&g);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *g = (litryn_general_edit){.allocator = allocator, .source = source, .revision = revision};
    *out = g;
    r = litryn_vector_init(&g->edits, allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit));
    r = r == LITRYN_OK
            ? litryn_vector_init(&g->offsets, allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&g->bytes, allocator, 1, 1) : r;
    return r == LITRYN_OK
               ? litryn_vector_init(&g->atoms, allocator, sizeof(size_t), _Alignof(size_t))
               : r;
}

litryn_result litryn_general_edit_plan(litryn_allocator allocator, const litryn_source *source,
                                       litryn_u64 revision, const litryn_syntax_tree *syntax,
                                       size_t start, size_t end, const void *text, size_t length,
                                       litryn_general_edit_kind kind, const litryn_vector *free,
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
    litryn_result r = create(allocator, source, revision, &g);
    const general_context c = {allocator, source, revision, syntax, litryn_source_length(source),
                               free};
    bool planned = false;
    if (r == LITRYN_OK)
    {
        r = plan_edits(&c, start, end, text, length, kind, ending, false, g, &planned);
    }
    if (r == LITRYN_OK && planned && kind == LITRYN_GENERAL_EDIT_REPLACE && !length)
    {
        r = shown_caret(&c, start, g);
    }
    if (r != LITRYN_OK || !planned)
    {
        litryn_general_edit_destroy(g);
        return r;
    }
    *out = g;
    return LITRYN_OK;
}

/* Where the paragraph round [a, b) in the body of pa->at[level - 1] starts and ends when nothing
 * of it is left before a (*before) or after b (*after): past the scopes that empty with it. */
static void empty_sides(const general_context *c, const scope_path *pa, const scope_path *pb,
                        size_t level, size_t a, size_t b, size_t *from, size_t *to, bool *before,
                        bool *after)
{
    const scope *holder = &pa->at[level - 1];
    size_t unused = 0;
    *from = a;
    *to = b;
    *before = *after = true;
    for (size_t i = pa->depth; *before && i > level; --i)
    {
        *before = blank_between(c, pa->at[i - 1].open_end, *from);
        *from = pa->at[i - 1].start;
    }
    for (size_t i = pb->depth; *after && i > level; --i)
    {
        *after = blank_between(c, *to, pb->at[i - 1].close_start);
        *to = pb->at[i - 1].end;
    }
    *before = *before && paragraph_left(c, holder->open_end, *from, &unused);
    *after = *after && paragraph_right(c, holder->close_start, *to, &unused);
}

/* Whether a place takes text of one paragraph alone: a heading, a caption or a table's cell. */
static bool one_paragraph(const scope_path *path, size_t common)
{
    for (size_t i = 0; i < path->depth; ++i)
    {
        const scope *s = &path->at[i];
        if ((s->single && i < common) || s->caption || s->kind == SCOPE_TABLE ||
            s->kind == SCOPE_ROW || s->kind == SCOPE_CELL)
        {
            return true;
        }
    }
    return false;
}

/* The place a paste goes to: the scopes round its ends, how many hold both, the one whose body its
 * paragraphs go into, whether its ends stand in two items of that list (`parted`), and whether what
 * goes in are items of the list the place is in. */
typedef struct paste_place
{
    scope_path pa, pb;
    size_t common, level;
    bool one, items, own, between, parted;
} paste_place;

static litryn_result place_of(const general_context *c, size_t a, size_t b, bool items,
                              paste_place *out, bool *found)
{
    *found = false;
    litryn_result r = path_of(c, a, &out->pa);
    r = r == LITRYN_OK ? path_of(c, b, &out->pb) : r;
    if (r != LITRYN_OK || out->pa.overflow || out->pb.overflow)
    {
        return r;
    }
    out->common = 0;
    while (out->common < out->pa.depth && out->common < out->pb.depth &&
           out->pa.at[out->common].node == out->pb.at[out->common].node)
    {
        ++out->common;
    }
    if (!out->common)
    {
        return r;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const scope_path *path = k ? &out->pb : &out->pa;
        for (size_t i = 0; i < path->depth; ++i)
        {
            /* Literal text and maths take no other source; a note is a story of its own. */
            if (path->at[i].literal || (path->at[i].note && i >= out->common) ||
                path->at[i].close_start == path->at[i].end)
            {
                return r;
            }
        }
    }
    out->level = out->common;
    while (out->level > 1 && out->pa.at[out->level - 1].kind == SCOPE_INLINE)
    {
        --out->level;
    }
    out->one = one_paragraph(&out->pa, out->common) || one_paragraph(&out->pb, out->common);
    const bool item = out->level > 1 && out->pa.at[out->level - 1].item;
    out->parted = out->level < out->pa.depth && out->level < out->pb.depth &&
                  out->pa.at[out->level].item && out->pb.at[out->level].item;
    out->items = items && !out->one && (item || out->parted);
    out->own = out->items || item || out->pa.at[out->level - 1].flow;
    out->level -= out->items && item;
    *found = true;
    return r;
}

/* The line endings missing between a paste between blocks and what stands beside it in [from, to),
 * after it or before it: a blank line parts them. */
static litryn_result apart(const general_context *c, size_t from, size_t to, bool after,
                           litryn_general_edit *g)
{
    size_t lines = 0;
    unsigned char x = 0;
    while (from < to && byte_at(c, after ? from : to - 1, &x) && blank(x))
    {
        /* A CRLF is one line ending. */
        unsigned char beside = 0;
        const bool pair = to - from > 1 && byte_at(c, after ? from + 1 : to - 2, &beside) &&
                          (after ? x == '\r' && beside == '\n' : x == '\n' && beside == '\r');
        lines += x == '\n' || x == '\r';
        from += after ? 1U + pair : 0;
        to -= after ? 0 : 1U + pair;
    }
    litryn_result r = LITRYN_OK;
    for (; r == LITRYN_OK && from < to && lines < 2; ++lines)
    {
        r = append(&g->bytes, g->ending, strlen(g->ending));
    }
    return r;
}

static void keep_shed(litryn_general_edit *g, size_t which, const litryn_fragment_part *joined)
{
    g->shed[which][0] = joined ? joined->start : 0;
    g->shed[which][1] = joined ? joined->text_start : 0;
}

bool litryn_general_edit_sheds(const litryn_general_edit *g, size_t at)
{
    return g && ((at >= g->shed[0][0] && at < g->shed[0][1]) ||
                 (at >= g->shed[1][0] && at < g->shed[1][1]));
}

/* Whether a heading, a quote or a `\\block` opens as the bytes [from, to) of a fragment do. */
static bool opens_as(const general_context *c, const scope *s, const unsigned char *bytes,
                     size_t from, size_t to)
{
    bool same = s->flow && s->open_end - s->start == to - from;
    for (size_t at = s->start; same && at < s->open_end; ++at)
    {
        unsigned char x = 0;
        same = byte_at(c, at, &x) && x == bytes[from + (at - s->start)];
    }
    return same;
}

/* Where a list, a quote or a `\\block` at the edge of a paste goes on in the one the place stands
 * in: 1 + the scope of `path` from `level` on that is of its kind, a list or opened the same, whose
 * item or paragraph at the place takes the text of the part `edge`, outside a block that opens as
 * that part's own does; 0 for none. */
static size_t continued(const general_context *c, const scope_path *path, size_t level,
                        const unsigned char *bytes, const litryn_fragment_part *part,
                        const litryn_fragment_part *edge)
{
    if (part->text || !part->inner_count || !edge->text)
    {
        return 0;
    }
    size_t own = path->depth;
    while (own > level &&
           !(edge->header && opens_as(c, &path->at[own - 1], bytes, edge->start, edge->text_start)))
    {
        --own;
    }
    for (size_t i = own > level ? own - 1 : path->depth; i > level; --i)
    {
        if (part->list ? i < path->depth && path->at[i].item
                       : opens_as(c, &path->at[i - 1], bytes, part->start, part->open_end))
        {
            return i;
        }
    }
    return 0;
}

/* The wrappers in force at the end of `path`, innermost first, as litryn_fragment_text reads them:
 * their openings' bytes in `bytes`, `around` over those. One that sets a value hides what is round
 * it. */
static litryn_result in_force(const general_context *c, const scope_path *path, size_t level,
                              litryn_vector *bytes, litryn_vector *around)
{
    static const char *const simple[] = {"\\strong{", "\\emph{", "\\strike{", "\\underline{"};
    litryn_result r = litryn_vector_init(bytes, c->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(around, c->allocator, sizeof(litryn_fragment_opening),
                                            _Alignof(litryn_fragment_opening))
                       : r;
    bool sets = false;
    for (size_t i = path->depth; r == LITRYN_OK && !sets && i > level; --i)
    {
        const scope *s = &path->at[i - 1];
        if (s->kind != SCOPE_INLINE || s->note || s->literal || s->caption)
        {
            break;
        }
        const size_t at = bytes->length;
        r = append_source(c, bytes, s->start, s->open_end);
        const litryn_fragment_opening opening = {NULL, bytes->length - at};
        r = r == LITRYN_OK ? litryn_vector_append(around, &opening, 1) : r;
        sets = true;
        for (size_t k = 0; r == LITRYN_OK && k < sizeof(simple) / sizeof(*simple); ++k)
        {
            sets = sets && (strlen(simple[k]) != opening.length ||
                            memcmp((const char *)bytes->data + at, simple[k], opening.length) != 0);
        }
    }
    litryn_fragment_opening *opening = around->data;
    for (size_t i = 0, at = 0; r == LITRYN_OK && i < around->length; at += opening[i++].length)
    {
        opening[i].bytes = (const unsigned char *)bytes->data + at;
    }
    return r;
}

/* A part's text as it goes in at the end of `path`, appended to `out`: without the wrappers in
 * force there. */
static litryn_result text_there(const general_context *c, const scope_path *path, size_t level,
                                const litryn_fragment *f, const litryn_fragment_part *part,
                                litryn_vector *out, size_t *after)
{
    litryn_vector bytes = {0};
    litryn_vector around = {0};
    litryn_result r = in_force(c, path, level, &bytes, &around);
    r = r == LITRYN_OK ? litryn_fragment_text(f, part, around.data, around.length, out, after) : r;
    litryn_vector_destroy(&around);
    litryn_vector_destroy(&bytes);
    return r;
}

static litryn_result append_breaks(litryn_general_edit *g, int lines)
{
    litryn_result r = LITRYN_OK;
    for (; r == LITRYN_OK && lines > 0; --lines)
    {
        r = append(&g->bytes, g->ending, strlen(g->ending));
    }
    return r;
}

/* A fragment's paragraphs and blocks in place of [a, b): the paragraph there ends after the
 * first's text and goes on after the last's, each half keeping its own kind; a first or last part
 * that is no paragraph, or a paragraph of its own kind where the half beside it is empty, stands
 * whole, but one of the kind the place stands in goes on there (EDITING "Copied source"). */
static litryn_result plan_parts(const general_context *c, const paste_place *place, size_t a,
                                size_t b, const litryn_fragment *f,
                                const litryn_fragment_part *parts, size_t count,
                                litryn_general_edit *g, bool *planned)
{
    const size_t le_length = strlen(g->ending);
    const size_t level = place->level;
    const scope_path *pa = &place->pa;
    const scope_path *pb = &place->pb;
    litryn_vector *bytes = &g->bytes;
    size_t length = 0;
    const unsigned char *source = litryn_fragment_bytes(f, &length);
    bool lead = false;
    bool tail = false;
    litryn_fragment_spaces(f, &lead, &tail);
    size_t from = 0;
    size_t to = 0;
    bool before = false;
    bool after = false;
    empty_sides(c, pa, pb, level, a, b, &from, &to, &before, &after);
    before = before || place->between;
    after = after || place->between;
    const litryn_fragment_part *last = &parts[count - 1];
    /* The parts whose text joins the halves: the first and the last, or those within them. */
    const litryn_fragment_part *inner = litryn_fragment_inner(f);
    const litryn_fragment_part *head = parts->inner_count ? inner + parts->inner : parts;
    const litryn_fragment_part *foot =
        last->inner_count ? inner + last->inner + last->inner_count - 1 : last;
    const size_t into = place->between ? 0 : continued(c, pa, level, source, parts, head);
    const size_t out_of = place->between || (into && count == 1 && foot == head)
                              ? 0
                              : continued(c, pb, level, source, last, foot);
    head = into ? head : parts;
    foot = out_of ? foot : last;
    const bool joins_first = into || (parts->text && (place->own || !(before && parts->header)));
    const bool joins_last =
        out_of || (count > 1 && last->text && (place->own || !(after && last->header)));
    keep_shed(g, 0, joins_first ? head : NULL);
    keep_shed(g, 1, joins_last ? foot : NULL);
    const bool in_items = place->items || place->parted;
    const bool keeps_left = !before || into || (in_items && joins_first);
    const bool keeps_right = !after || out_of || (in_items && joins_last);
    const int lines = in_items ? 1 : 2;
    planned_edit e = {keeps_left ? a : from, keeps_right ? b : to, bytes->length, 0};
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_edit_post_kind post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    size_t caret = 0;
    litryn_result r =
        place->between ? apart(c, pa->at[level - 1].open_end, a, false, g) : LITRYN_OK;
    if (joins_first && head->text_end > head->text_start)
    {
        r = lead && keeps_left
                ? append_pasted(g, (const unsigned char *)" ", 1, false, false, false)
                : r;
        litryn_vector text = {0};
        size_t behind = 0;
        r = r == LITRYN_OK ? litryn_vector_init(&text, c->allocator, 1, 1) : r;
        r = r == LITRYN_OK
                ? text_there(c, pa, keeps_left ? level : pa->depth, f, head, &text, &behind)
                : r;
        r = r == LITRYN_OK ? append_pasted(g, text.data, text.length, false, false, false) : r;
        litryn_vector_destroy(&text);
        caret = bytes->length + (head->end - head->text_end);
    }
    else if (joins_first && !keeps_left)
    {
        r = atom(g, "\\blankline"); /* A break pasted at its paragraph's start. */
    }
    /* The rest of a first part going on where the place stands, before that scope closes. */
    const litryn_fragment_part *rest = head + parts->inner_count - (out_of && count == 1);
    for (size_t i = pa->depth; r == LITRYN_OK && keeps_left && i > level; --i)
    {
        if (i == into && head + 1 < rest)
        {
            r = append_breaks(g, parts->list ? 1 : 2);
            r = r == LITRYN_OK ? append_lines(bytes, source + head[1].start,
                                              rest[-1].end - head[1].start, g->ending)
                               : r;
            caret = bytes->length;
        }
        r = r == LITRYN_OK ? close_scope(c, &pa->at[i - 1], NULL, true, bytes) : r;
    }
    g->comment_start = bytes->length;
    r = r == LITRYN_OK ? kept_comments(c, pa->at[place->common - 1].body, e.start, e.end, bytes,
                                       (const unsigned char *)g->ending, le_length)
                       : r;
    g->comment_end = bytes->length;
    const size_t first = joins_first;
    const size_t end = count > first ? count - joins_last : first;
    bool begun = joins_first || keeps_left;
    if (r == LITRYN_OK && first < end)
    {
        r = append_breaks(g, begun ? lines : 0);
        r = r == LITRYN_OK ? append_lines(bytes, source + parts[first].start,
                                          parts[end - 1].end - parts[first].start, g->ending)
                           : r;
        begun = true;
        caret = bytes->length;
    }
    const bool stands = !joins_last && !keeps_right; /* The last part ends the paste. */
    if (stands && last->caret && !into)
    {
        litryn_vector after_text = {0};
        r = r == LITRYN_OK ? litryn_vector_init(&after_text, c->allocator, 1, 1) : r;
        r = r == LITRYN_OK ? append_lines(&after_text, source + last->caret,
                                          last->end - last->caret, g->ending)
                           : r;
        caret -= after_text.length;
        litryn_vector_destroy(&after_text);
    }
    else
    {
        r = r == LITRYN_OK ? append_breaks(g, begun ? lines : 0) : r;
        for (size_t i = level; r == LITRYN_OK && keeps_right && i <= pb->depth; ++i)
        {
            if (i == out_of)
            {
                /* What comes before it in a last part going on where the place stands, but what
                 * the first half has taken of it. */
                const litryn_fragment_part *own = inner + last->inner;
                const bool more = own < foot && !(into && count == 1);
                r = more ? append_lines(bytes, source + own->start, foot[-1].end - own->start,
                                        g->ending)
                         : r;
                r = r == LITRYN_OK && more ? append_breaks(g, last->list ? 1 : 2) : r;
            }
            r = r == LITRYN_OK && i < pb->depth ? reopen(c, &pb->at[i], b, bytes) : r;
        }
        caret = bytes->length;
        const bool text = joins_last && foot->text_end > foot->text_start;
        if (r == LITRYN_OK && text)
        {
            litryn_vector shown = {0};
            size_t behind = 0;
            r = litryn_vector_init(&shown, c->allocator, 1, 1);
            r = r == LITRYN_OK
                    ? text_there(c, pb, keeps_right ? level : pb->depth, f, foot, &shown, &behind)
                    : r;
            r = r == LITRYN_OK ? append_pasted(g, shown.data, shown.length, false, false, false)
                               : r;
            litryn_vector_destroy(&shown);
            r = r == LITRYN_OK && tail && keeps_right
                    ? append_pasted(g, (const unsigned char *)" ", 1, false, false, false)
                    : r;
            caret = bytes->length - (tail && keeps_right ? 0 : behind);
        }
        else if (r == LITRYN_OK)
        {
            affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            if (!keeps_right)
            {
                r = atom(g, "\\blankline");
                post_kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            }
        }
    }
    r = r == LITRYN_OK && place->between ? apart(c, b, pa->at[level - 1].close_start, true, g) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    e.length = bytes->length - e.offset;
    return commit_plan(c, pa, level, &e, 1, e.start + caret - e.offset, affinity, post_kind, g,
                       planned);
}

litryn_result litryn_general_edit_in_literal(litryn_allocator allocator,
                                             const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, bool *literal)
{
    if (!source || !syntax || !literal || start > end || end > litryn_source_length(source) ||
        litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const general_context c = {allocator, source, revision, syntax, litryn_source_length(source),
                               NULL};
    scope_path a;
    scope_path b;
    litryn_result r = path_of(&c, start, &a);
    r = r == LITRYN_OK ? path_of(&c, end, &b) : r;
    *literal = r == LITRYN_OK && a.depth && a.depth == b.depth && a.at[a.depth - 1].literal &&
               a.at[a.depth - 1].node == b.at[b.depth - 1].node;
    return r;
}

litryn_result litryn_general_edit_headers(litryn_allocator allocator, const litryn_source *source,
                                          litryn_u64 revision, const litryn_syntax_tree *syntax,
                                          size_t start, size_t end, bool text, litryn_vector *out,
                                          size_t *closers)
{
    if (!source || !syntax || !out || !closers || start > end ||
        end > litryn_source_length(source) || litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const general_context c = {allocator, source, revision, syntax, litryn_source_length(source),
                               NULL};
    paste_place place;
    bool found = false;
    *closers = 0;
    litryn_result r = place_of(&c, start, end, false, &place, &found);
    /* Between two items of a list it is as in the text the list stands in. */
    size_t inside = (text ? place.common : place.level) - place.parted;
    while (!text && inside > 1 && place.pa.at[inside - 1].single)
    {
        --inside;
    }
    for (size_t i = 1; r == LITRYN_OK && found && i < inside; ++i)
    {
        const scope *s = &place.pa.at[i];
        r = append_source(&c, out, s->start, s->open_end);
        ++*closers;
    }
    return r;
}

litryn_result
litryn_general_edit_paste_plan(litryn_allocator allocator, const litryn_source *source,
                               litryn_u64 revision, const litryn_syntax_tree *syntax, size_t start,
                               size_t end, const litryn_fragment *f, litryn_general_paste_place at,
                               litryn_authored_edit_line_ending ending, litryn_general_edit **out)
{
    if (!out || !source || !syntax || !f || start > end || end > litryn_source_length(source) ||
        ending > LITRYN_AUTHORED_EDIT_LINE_CR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    size_t count = 0;
    size_t item_count = 0;
    const litryn_fragment_part *parts = litryn_fragment_parts(f, &count);
    const litryn_fragment_part *items = NULL;
    if (count == 1 && parts->list)
    {
        items = litryn_fragment_inner(f) + parts->inner;
        item_count = parts->inner_count;
    }
    const general_context c = {allocator, source, revision, syntax, litryn_source_length(source),
                               NULL};
    paste_place place;
    bool found = false;
    litryn_result r = place_of(&c, start, end, item_count != 0, &place, &found);
    if (r != LITRYN_OK || !found || !count)
    {
        return r;
    }
    parts = place.items ? items : parts;
    count = place.items ? item_count : count;
    const bool one = at == LITRYN_GENERAL_PASTE_ONE_PARAGRAPH || place.one;
    place.between = at == LITRYN_GENERAL_PASTE_BETWEEN;
    size_t from = 0;
    size_t to = 0;
    bool before = false;
    bool after = false;
    empty_sides(&c, &place.pa, &place.pb, place.level, start, end, &from, &to, &before, &after);
    const litryn_fragment_part *const last = &parts[count - 1];
    if (place.parted && !place.items &&
        (count > 2 || !parts->text || !last->text || (before && parts->header) ||
         (after && last->header)))
    {
        /* What stands between two items parts their list. */
        --place.level;
        place.parted = false;
        empty_sides(&c, &place.pa, &place.pb, place.level, start, end, &from, &to, &before, &after);
    }
    /* One paragraph's text goes in as typed text does, unless it is of a kind of its own and the
     * paragraph there is empty and of none. */
    const bool text = !place.between && count == 1 && parts->text &&
                      (one || place.own || !(parts->header && before && after));
    if (one && !(text && parts->in_line))
    {
        return LITRYN_OK;
    }
    litryn_general_edit *g = NULL;
    r = create(allocator, source, revision, &g);
    bool planned = false;
    if (r == LITRYN_OK)
    {
        g->pasted = true;
        g->ending = endings[ending];
    }
    if (r == LITRYN_OK && text)
    {
        keep_shed(g, 0, parts);
        bool lead = false;
        bool tail = false;
        size_t behind = 0;
        litryn_fragment_spaces(f, &lead, &tail);
        litryn_vector typed = {0};
        r = litryn_vector_init(&typed, allocator, 1, 1);
        r = r == LITRYN_OK && lead ? append(&typed, " ", 1) : r;
        r = r == LITRYN_OK ? text_there(&c, &place.pa, place.level, f, parts, &typed, &behind) : r;
        r = r == LITRYN_OK && tail ? append(&typed, " ", 1) : r;
        r = r == LITRYN_OK ? plan_edits(&c, start, end, typed.data, typed.length,
                                        LITRYN_GENERAL_EDIT_REPLACE, ending, false, g, &planned)
                           : r;
        litryn_vector_destroy(&typed);
        /* The caret after the last character, inside the wrappers that end with it. */
        g->post.start -= planned && !tail ? behind : 0;
    }
    else if (r == LITRYN_OK)
    {
        r = plan_parts(&c, &place, start, end, f, parts, count, g, &planned);
    }
    if (r != LITRYN_OK || !planned)
    {
        litryn_general_edit_destroy(g);
        return r;
    }
    *out = g;
    return LITRYN_OK;
}

/* The comments in [from, to) under `id`, as the spans that go with them: a line holding nothing
 * else whole, another's from the spaces before it. */
static litryn_result comment_spans(const general_context *c, size_t id, size_t from, size_t to,
                                   litryn_vector *out)
{
    for (size_t child = child_reaching(c, id, from); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK || info.start >= to)
        {
            return r;
        }
        span held = {info.start, info.start + info.length};
        if (held.end <= from)
        {
            continue;
        }
        if (info.kind == LITRYN_SYNTAX_COMMENT)
        {
            unsigned char x = 0;
            while (held.start > from && byte_at(c, held.start - 1, &x) && (x == ' ' || x == '\t'))
            {
                --held.start;
            }
            const bool line =
                held.start == from || !byte_at(c, held.start - 1, &x) || x == '\n' || x == '\r';
            if (line && byte_at(c, held.end, &x) && (x == '\n' || x == '\r'))
            {
                held.end += x == '\r' && byte_at(c, held.end + 1, &x) && x == '\n' ? 2 : 1;
            }
            held.end = held.end < to ? held.end : to;
            r = litryn_vector_push(out, &held, sizeof(held));
        }
        else if (info.child_count)
        {
            r = comment_spans(c, child, from, to, out);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

/* The bytes [from, to) without their comments. */
static litryn_result append_shown(const general_context *c, size_t from, size_t to,
                                  litryn_vector *out)
{
    litryn_vector comments = {0};
    litryn_result r = litryn_vector_init(&comments, c->allocator, sizeof(span), _Alignof(span));
    r = r == LITRYN_OK ? comment_spans(c, litryn_syntax_tree_root(c->syntax), from, to, &comments)
                       : r;
    const span *comment = comments.data;
    for (size_t i = 0; r == LITRYN_OK && i < comments.length; ++i)
    {
        r = append_source(c, out, from, comment[i].start);
        from = comment[i].end > from ? comment[i].end : from;
    }
    r = r == LITRYN_OK ? append_source(c, out, from, to) : r;
    litryn_vector_destroy(&comments);
    return r;
}

/* The cells of a row that end before `at` (`before`) or start after it, each written empty, so
 * those copied stand in their own columns. */
static litryn_result empty_cells(const general_context *c, size_t owner, size_t at, bool before,
                                 litryn_vector *out)
{
    litryn_result r = LITRYN_OK;
    for (size_t child = first_child(c, owner); r == LITRYN_OK && child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            break;
        }
        if (info.kind == LITRYN_SYNTAX_PARAGRAPH || info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            r = empty_cells(c, child, at, before, out);
            continue;
        }
        if (before ? info.start + info.length > at : info.start < at)
        {
            continue;
        }
        scope s;
        if (info.kind == LITRYN_SYNTAX_CELL_SEPARATOR)
        {
            r = append(out, before ? "| " : " |", 2);
        }
        else if (scope_of(c, child, &info, &s) && s.kind == SCOPE_CELL)
        {
            r = append_source(c, out, s.start, s.open_end);
            r = r == LITRYN_OK ? append(out, "}", 1) : r;
        }
    }
    return r;
}

/* Whether a bare row's cell ends in [a, b). */
static bool cells_part(const general_context *c, size_t owner, size_t a, size_t b)
{
    for (size_t child = first_child(c, owner); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        if (node(c, child, &info) == LITRYN_OK &&
            ((info.kind == LITRYN_SYNTAX_CELL_SEPARATOR && info.start >= a && info.start < b) ||
             (info.kind == LITRYN_SYNTAX_PARAGRAPH && cells_part(c, child, a, b))))
        {
            return true;
        }
    }
    return false;
}

/* How many of the scopes holding both ends of [a, b) stay out of a copy of it: those round it are
 * copied that are inline, that are a paragraph's own kind when it takes all of it, or that the
 * parts it takes cannot stand without (a list round items, a table round cells). */
static size_t copied_level(const general_context *c, const scope_path *path, const scope_path *pb,
                           size_t common, size_t a, size_t b)
{
    static const char *const holders[] = {"list", "table", "row", "figure"};
    size_t level = common;
    bool whole = true;
    for (size_t k = path->depth; whole && k > common; --k)
    {
        whole = blank_between(c, path->at[k - 1].open_end, a);
        a = path->at[k - 1].start;
    }
    for (size_t k = pb->depth; whole && k > common; --k)
    {
        whole = blank_between(c, b, pb->at[k - 1].close_start);
        b = pb->at[k - 1].end;
    }
    while (level > 1)
    {
        const scope *s = &path->at[level - 1];
        char name[GENERAL_NAME];
        const bool holder =
            s->kind != SCOPE_INLINE &&
            name_is(name, command_name(c, s->node, name), holders,
                    sizeof(holders) / sizeof(*holders)) &&
            (s->kind != SCOPE_ROW || level < path->depth || cells_part(c, s->body, a, b));
        whole = whole && blank_between(c, s->open_end, a) && blank_between(c, b, s->close_start);
        if (s->kind != SCOPE_INLINE && s->kind != SCOPE_LITERAL && !holder &&
            !(whole && (s->flow || s->item || s->literal)))
        {
            break;
        }
        a = s->start;
        b = s->end;
        --level;
    }
    return level;
}

/* Whether a block's brace stands on a line of its own, apart from what the body holds: the opening
 * one, or the closer (`after`). A copy writes them so too. */
static bool brace_apart(const general_context *c, const scope *s, bool after)
{
    unsigned char x = 0;
    if ((s->kind != SCOPE_BLOCK && s->kind != SCOPE_TABLE) || s->literal)
    {
        return false;
    }
    for (size_t at = after ? s->close_start : s->open_end;
         (after ? at > s->open_end : at < s->close_start) && byte_at(c, after ? at - 1 : at, &x) &&
         blank(x);
         at += after ? SIZE_MAX : 1)
    {
        if (x == '\n' || x == '\r')
        {
            return true;
        }
    }
    return false;
}

/* The scopes of `path` from `level` in, opened round what starts at `at`. */
static litryn_result open_copied(const general_context *c, const scope_path *path, size_t level,
                                 size_t at, size_t to, litryn_vector *out)
{
    respelling spelling;
    const respelling *spelled = NULL;
    litryn_result r = kept_spelling(c, path, level, at, to, NULL, 0, &spelling, &spelled);
    for (size_t k = level; r == LITRYN_OK && k < path->depth; ++k)
    {
        const scope *s = &path->at[k];
        const bool inner = k + 1 == path->depth;
        r = s->kind == SCOPE_VERBATIM ? reopen(c, s, at, out)
                                      : open_scope(c, s, inner ? spelled : NULL, false, out);
        r = r == LITRYN_OK && brace_apart(c, s, false) && (!inner || at > s->open_end)
                ? append(out, "\n", 1)
                : r;
        r = r == LITRYN_OK && s->kind == SCOPE_ROW
                ? empty_cells(c, s->body, inner ? at : path->at[k + 1].start, true, out)
                : r;
    }
    return r;
}

static litryn_result close_copied(const general_context *c, const scope_path *path, size_t level,
                                  size_t from, size_t at, litryn_vector *out)
{
    respelling spelling;
    const respelling *spelled = NULL;
    litryn_result r = kept_spelling(c, path, level, from, at, NULL, 0, &spelling, &spelled);
    for (size_t k = path->depth; r == LITRYN_OK && k > level; --k)
    {
        const scope *s = &path->at[k - 1];
        const bool inner = k == path->depth;
        r = s->kind == SCOPE_ROW ? empty_cells(c, s->body, inner ? at : path->at[k].end, false, out)
                                 : r;
        r = r == LITRYN_OK && brace_apart(c, s, true) &&
                    ((const unsigned char *)out->data)[out->length - 1] != '\n'
                ? append(out, "\n", 1)
                : r;
        r = r == LITRYN_OK ? close_scope(c, s, inner ? spelled : NULL, false, out) : r;
    }
    return r;
}

/* An end of a copy moved out of the scopes it takes nothing of: past those `a` ends, or before
 * those `b` starts; *broke when a block's edge is one. */
static litryn_result shed(const general_context *c, size_t *at, bool forward, size_t limit,
                          bool *broke)
{
    for (;;)
    {
        scope_path path;
        const litryn_result r = path_of(c, *at, &path);
        const scope *s = path.depth > 1 ? &path.at[path.depth - 1] : NULL;
        if (r != LITRYN_OK || path.overflow || !s ||
            (forward ? limit <= s->end : limit >= s->start))
        {
            return r;
        }
        /* The blanks beside a block's brace show nothing. */
        const size_t edge = forward ? s->close_start : s->open_end;
        const bool block = (s->kind == SCOPE_BLOCK && !s->literal) || s->kind == SCOPE_TABLE;
        if (*at != edge && !(block && blank_between(c, forward ? *at : edge, forward ? edge : *at)))
        {
            return r;
        }
        *at = forward ? s->end : s->start;
        /* An item's line ending stands between items, not in what is copied. */
        *at = forward && (s->item || s->kind == SCOPE_ROW) ? skip_blank(c, *at, limit) : *at;
        *broke = *broke || (s->kind == SCOPE_BLOCK && s->flow) || s->kind == SCOPE_VERBATIM;
    }
}

/* The source of [a, b) with the scopes it needs to stand alone. */
static litryn_result copy_range(const general_context *c, size_t a, size_t b, litryn_vector *out,
                                bool *copied)
{
    static const char gap[] = "\n\n";
    bool broke_before = false;
    bool broke_after = false;
    *copied = false;
    litryn_result r = shed(c, &a, true, b, &broke_before);
    r = r == LITRYN_OK ? shed(c, &b, false, a, &broke_after) : r;
    scope_path pa;
    scope_path pb;
    r = r == LITRYN_OK ? path_of(c, a, &pa) : r;
    r = r == LITRYN_OK ? path_of(c, b, &pb) : r;
    if (r != LITRYN_OK || pa.overflow || pb.overflow || a >= b)
    {
        return r;
    }
    size_t common = 0;
    while (common < pa.depth && common < pb.depth && pa.at[common].node == pb.at[common].node)
    {
        ++common;
    }
    if (!common)
    {
        return r;
    }
    /* A note's text is a story of its own: a copy from it reaches its end, one into it starts at
     * its start, as an edit's range does. */
    for (size_t k = common; k < pa.depth || k < pb.depth; ++k)
    {
        if (k < pa.depth && pa.at[k].note)
        {
            return copy_range(c, a, pa.at[k].close_start, out, copied);
        }
        if (k < pb.depth && pb.at[k].note)
        {
            return copy_range(c, pb.at[k].open_end, b, out, copied);
        }
    }
    r = broke_before ? append(out, gap, 2) : r;
    /* A caption at its figure's end leaves the figure behind: its text is a paragraph. */
    for (size_t k = common + 1; r == LITRYN_OK && k < pa.depth; ++k)
    {
        const scope *caption = &pa.at[k];
        const scope *figure = &pa.at[k - 1];
        if (!caption->caption || !blank_between(c, caption->end, figure->close_start))
        {
            continue;
        }
        r = open_copied(c, &pa, k + 1, a, SIZE_MAX, out);
        r = r == LITRYN_OK ? append_shown(c, a, caption->close_start, out) : r;
        r = r == LITRYN_OK ? append(out, gap, 2) : r;
        a = skip_blank(c, figure->end, b);
        if (r != LITRYN_OK || a >= b)
        {
            *copied = r == LITRYN_OK;
            return r;
        }
        r = path_of(c, a, &pa);
        break;
    }
    const size_t level = copied_level(c, &pa, &pb, common, a, b);
    /* Part of a listing, or of other literal text, is its characters alone. */
    if (r != LITRYN_OK ||
        (level == common && pa.at[common - 1].literal && pa.at[common - 1].kind != SCOPE_LITERAL))
    {
        return r;
    }
    const bool same = pa.depth == common && pb.depth == common; /* Both ends in one body. */
    r = open_copied(c, &pa, level, a, same ? b : SIZE_MAX, out);
    r = r == LITRYN_OK ? append_shown(c, a, b, out) : r;
    r = r == LITRYN_OK ? close_copied(c, &pb, level, same ? a : 0, b, out) : r;
    r = r == LITRYN_OK && broke_after ? append(out, gap, 2) : r;
    *copied = r == LITRYN_OK;
    return r;
}

litryn_result litryn_general_edit_copy(litryn_allocator allocator, const litryn_source *source,
                                       litryn_u64 revision, const litryn_syntax_tree *syntax,
                                       size_t start, size_t end, litryn_vector *out)
{
    if (!source || !syntax || !out || start > end || end > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {allocator, source, revision, syntax, litryn_source_length(source),
                               NULL};
    litryn_vector text = {0};
    litryn_fragment *f = NULL;
    bool copied = false;
    litryn_result r = litryn_vector_init(&text, allocator, 1, 1);
    r = r == LITRYN_OK ? copy_range(&c, start, end, &text, &copied) : r;
    /* Two hyphens copied from within a line stay text at the start of one. */
    const unsigned char *bytes = text.data;
    const bool hyphens = copied && text.length >= 2 && bytes[0] == '-' && bytes[1] == '-' &&
                         (text.length == 2 || blank(bytes[2]));
    if (r == LITRYN_OK && copied)
    {
        r = hyphens ? append(out, "\\", 1) : r;
        r = r == LITRYN_OK ? append(out, text.data, text.length) : r;
        r = r == LITRYN_OK ? litryn_fragment_read(allocator, out->data, out->length, &f) : r;
        if (!f || litryn_fragment_plain(f) || out->length > LITRYN_FRAGMENT_BYTES)
        {
            out->length = 0; /* Its plain text says all of it, or all that can be said. */
        }
    }
    litryn_fragment_destroy(f);
    litryn_vector_destroy(&text);
    return r;
}

/* The calls lying whole in [from, to) below `id`, the outermost only: *count of them, the last's
 * extent in [*start, *end). */
static litryn_result calls_within(const general_context *c, size_t id, size_t from, size_t to,
                                  size_t *count, size_t *start, size_t *end, size_t *call)
{
    for (size_t child = child_reaching(c, id, from); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK || info.start >= to)
        {
            return r;
        }
        const size_t e = info.start + info.length;
        if (e <= from || info.kind == LITRYN_SYNTAX_TOKEN)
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
            *call = child;
            continue;
        }
        r = calls_within(c, child, from, to, count, start, end, call);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

/* What stands of [from, to) in `id`'s children: false for more than a space's source
 * (litryn_general_edit_space). `end`: where the innermost inline command holding `id` ends. */
static bool space_alone(const general_context *c, size_t id, size_t from, size_t to, size_t end,
                        size_t depth, litryn_general_edit_space *out)
{
    for (size_t child = child_reaching(c, id, from + 1); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info part;
        if (node(c, child, &part) != LITRYN_OK)
        {
            return false;
        }
        if (part.start >= to)
        {
            break;
        }
        if (part.kind == LITRYN_SYNTAX_TOKEN || part.kind == LITRYN_SYNTAX_TRIVIA)
        {
            continue; /* An inline command's brace: what else has one is not gone into for part. */
        }
        const size_t last = part.start + part.length;
        if (part.kind == LITRYN_SYNTAX_SPACE || part.kind == LITRYN_SYNTAX_RAW_CONTENT ||
            part.kind == LITRYN_SYNTAX_SOFT_NEWLINE || part.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD)
        {
            out->end = out->alone ? out->end : end;
            out->from = out->alone ? out->from : part.start > from ? part.start : from;
            out->to = last < to ? last : to;
            out->alone = true;
            for (size_t at = part.start > from ? part.start : from;
                 part.kind != LITRYN_SYNTAX_SPACE && at < last && at < to; ++at)
            {
                unsigned char b = 0;
                if (!byte_at(c, at, &b) || !blank(b))
                {
                    return false;
                }
                out->line = out->line || b == '\n' || b == '\r';
            }
            continue;
        }
        scope held;
        const bool command = scope_of(c, child, &part, &held) &&
                             (held.kind == SCOPE_INLINE || held.kind == SCOPE_LITERAL);
        if (depth == GENERAL_DEPTH ||
            (!command && part.kind != LITRYN_SYNTAX_LITERAL && (part.start > from || last < to)) ||
            !space_alone(c, command ? held.body : child, from, to, command ? held.end : end,
                         depth + 1, out))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_general_edit_space_of(const litryn_source *source, litryn_u64 revision,
                                           const litryn_syntax_tree *syntax, size_t from, size_t to,
                                           litryn_general_edit_space *out)
{
    if (!source || !syntax || !out || from >= to || to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    *out = (litryn_general_edit_space){.end = SIZE_MAX};
    out->alone = space_alone(&c, 0, from, to, SIZE_MAX, 0, out) && out->alone;
    return LITRYN_OK;
}

/* Whether a `\\-` of prose ends at `at`. */
static bool hyphen_escaped(const general_context *c, size_t at)
{
    unsigned char pair[2];
    if (at < 2 || !byte_at(c, at - 1, &pair[1]) || pair[1] != '-' || !byte_at(c, at - 2, pair) ||
        pair[0] != '\\')
    {
        return false;
    }
    litryn_syntax_node_info leaf = {0};
    for (size_t id = litryn_syntax_tree_root(c->syntax);
         id != LITRYN_SYNTAX_NONE && node(c, id, &leaf) == LITRYN_OK;
         id = child_reaching(c, id, at - 1))
    {
    }
    return leaf.kind == LITRYN_SYNTAX_PROSE_ESCAPE && leaf.start == at - 2;
}

/* The first bytes, at most `count`, of the edited text from where edit `k` begins; how many. */
static size_t edited_bytes(const general_context *c, const litryn_vector *edits, size_t k,
                           unsigned char *out, size_t count)
{
    const litryn_source_edit *const e = edits->data;
    size_t at = e[k].start;
    size_t length = 0;
    while (length < count)
    {
        if (k < edits->length && e[k].start == at)
        {
            for (size_t i = 0; i < e[k].insert_length && length < count; ++i)
            {
                out[length++] = ((const unsigned char *)e[k].insert)[i];
            }
            at += e[k++].delete_length;
        }
        else if (byte_at(c, at++, out + length))
        {
            ++length;
        }
        else
        {
            break;
        }
    }
    return length;
}

/* Whether only blanks stand before `at` on its line, or an edit that ends at `kept` among them. */
static bool line_opens(const general_context *c, size_t kept, size_t at)
{
    unsigned char b = ' ';
    while (at > kept && byte_at(c, at - 1, &b) && (b == ' ' || b == '\t'))
    {
        --at;
    }
    return at == kept || b == '\n' || b == '\r';
}

litryn_result litryn_general_edit_hyphens(const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax, litryn_vector *edits,
                                          size_t *caret)
{
    if (!source || !syntax || !edits || !caret)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    size_t kept = 0; /* Where the source after the edits before this one begins, and its place in
                      * the edited text. */
    size_t made = 0;
    for (size_t k = 0; k < edits->length; ++k)
    {
        litryn_source_edit *const e = (litryn_source_edit *)edits->data + k;
        const size_t at = e->start;
        const size_t place = made + (at - kept);
        const bool escaped = at >= kept + 2 && hyphen_escaped(&c, at);
        const bool opens = escaped && line_opens(&c, kept, at - 2);
        kept = at + e->delete_length;
        made = place + e->insert_length;
        if (!escaped)
        {
            continue;
        }
        unsigned char was = 0;
        unsigned char now[2] = {0, 0};
        (void)byte_at(&c, at, &was);
        (void)edited_bytes(&c, edits, k, now, 2);
        if ((was == '-') == (now[0] == '-'))
        {
            continue;
        }
        /* Of a parted `\\--` its backslash; the soft hyphen, or of one that opens its line before
         * two hyphens the hyphen alone, since `--` there would open a comment. */
        const bool half = opens && now[0] == '-' && now[1] == '-';
        litryn_source_edit taken = {.start = at - (half ? 1 : 2),
                                    .delete_length = was == '-' || half ? 1 : 2};
        if (!half && bare_command_before(&c, at - 2))
        {
            taken.insert = LITRYN_EDIT_NAME_END;
            taken.insert_length = sizeof(LITRYN_EDIT_NAME_END) - 1;
        }
        if (*caret >= place)
        {
            /* Before the two hyphens of a `\\--` is before its backslash. */
            *caret = half && *caret == place ? place - 2
                                             : *caret - taken.delete_length + taken.insert_length;
        }
        made = made - taken.delete_length + taken.insert_length;
        if (!taken.insert_length && taken.start + taken.delete_length == at)
        {
            /* One edit with what follows it, as what is typed is one. */
            e->start = taken.start;
            e->delete_length += taken.delete_length;
            continue;
        }
        const litryn_result r = litryn_vector_append(edits, &taken, 1);
        if (r != LITRYN_OK)
        {
            return r;
        }
        litryn_source_edit *const list = edits->data;
        memmove(list + k + 1, list + k, (edits->length - 1 - k) * sizeof(*list));
        list[k++] = taken;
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
    scope_path pa;
    scope_path pb;
    litryn_result r = path_of(&c, a, &pa);
    r = r == LITRYN_OK ? path_of(&c, b, &pb) : r;
    if (r != LITRYN_OK || pa.overflow || pb.overflow)
    {
        return r;
    }
    size_t i = 0;
    size_t j = 0;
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

/* Whether node `id` holds prose text of its own: a text run, not blank, at any depth outside
 * arguments, also in a body a missing brace leaves open. */
static litryn_result holds_prose(const general_context *c, size_t id, bool *out)
{
    for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE && !*out;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (info.kind == LITRYN_SYNTAX_RAW_CONTENT)
        {
            unsigned char b;
            for (size_t i = info.start; !*out && i < info.start + info.length; ++i)
            {
                *out = byte_at(c, i, &b) && !blank(b);
            }
            continue;
        }
        r = info.kind == LITRYN_SYNTAX_ARGUMENTS ? LITRYN_OK : holds_prose(c, child, out);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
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
    size_t call = LITRYN_SYNTAX_NONE;
    litryn_result r =
        calls_within(&c, litryn_syntax_tree_root(syntax), from, to, &count, start, end, &call);
    bool prose = false;
    if (r == LITRYN_OK && count == 1)
    {
        r = holds_prose(&c, call, &prose);
    }
    *found = r == LITRYN_OK && count == 1 && !prose && blank_between(&c, from, *start) &&
             blank_between(&c, *end, to);
    return r;
}

/* The outermost call starting (`forward`) or ending at `at` within `id`; *alone, whether it stands
 * on lines of its own, *info then its extent with its line's ending. */
static litryn_result call_at(const general_context *c, size_t id, size_t at, bool forward,
                             size_t *call, litryn_syntax_node_info *info, bool *alone)
{
    for (size_t child = child_reaching(c, id, at); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info held;
        litryn_result r = node(c, child, &held);
        if (r != LITRYN_OK || held.start > at)
        {
            return r;
        }
        const size_t e = held.start + held.length;
        if (held.kind == LITRYN_SYNTAX_CONSTRUCT && (forward ? held.start == at : e == at))
        {
            *call = child;
            *info = held;
            *alone = false;
            return LITRYN_OK;
        }
        if (held.kind != LITRYN_SYNTAX_TOKEN)
        {
            r = call_at(c, child, at, forward, call, info, alone);
            if (r != LITRYN_OK || *call != LITRYN_SYNTAX_NONE)
            {
                if (r == LITRYN_OK && held.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT &&
                    info->start == held.start)
                {
                    info->length = held.length;
                    *alone = true;
                }
                return r;
            }
        }
    }
    return LITRYN_OK;
}

/* Calls a key beside selects before it takes them: displayed maths, an object and a figure
 * without a caption, which holds no text a key could reach. */
static const char *const apart_names[] = {
    "equation", "image",     "group",    "rectangle", "ellipse",  "line",    "path",
    "union",    "intersect", "subtract", "figure",    "contents", "endnotes"};

/* The call standing apart starting (`forward`) or ending at `at`: *found, its extent with its
 * line's ending in [*start, *end), the call's own ending at *call_end. */
static litryn_result apart_at(const general_context *c, size_t at, bool forward, size_t *start,
                              size_t *end, size_t *call_end, bool *found)
{
    size_t call = LITRYN_SYNTAX_NONE;
    litryn_syntax_node_info info = {0};
    bool alone = false;
    const litryn_result r =
        call_at(c, litryn_syntax_tree_root(c->syntax), at, forward, &call, &info, &alone);
    if (r != LITRYN_OK || call == LITRYN_SYNTAX_NONE || !alone || info.flags)
    {
        return r;
    }
    char name[GENERAL_NAME];
    const size_t n = command_name(c, call, name);
    litryn_syntax_node_info own;
    litryn_result named = node(c, call, &own);
    bool prose = false;
    if (named == LITRYN_OK && n == 6 && !memcmp(name, "figure", 6))
    {
        named = holds_prose(c, call, &prose);
    }
    if (named == LITRYN_OK && !prose &&
        name_is(name, n, apart_names, sizeof(apart_names) / sizeof(*apart_names)))
    {
        *start = info.start;
        *end = info.start + info.length;
        *call_end = own.start + own.length;
        *found = true;
    }
    return named;
}

static litryn_result apart_context(const litryn_source *source, litryn_u64 revision,
                                   const litryn_syntax_tree *syntax, general_context *c)
{
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    *c = (general_context){.source = source,
                           .revision = revision,
                           .syntax = syntax,
                           .length = litryn_source_length(source)};
    return LITRYN_OK;
}

litryn_result litryn_general_edit_call_apart(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t at,
                                             bool forward, size_t *start, size_t *end,
                                             size_t *call_end, bool *found)
{
    if (!source || !syntax || !start || !end || !call_end || !found ||
        at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *found = false;
    general_context c;
    litryn_result r = apart_context(source, revision, syntax, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t edge = at;
    bool line = false;
    unsigned char b;
    while (forward ? edge < c.length && byte_at(&c, edge, &b) && blank(b)
                   : edge && byte_at(&c, edge - 1, &b) && blank(b))
    {
        line = line || b == '\n' || b == '\r';
        edge = forward ? edge + 1 : edge - 1;
    }
    if (!line)
    {
        return LITRYN_OK;
    }
    /* An empty paragraph's marker after the caret goes by itself (EDITING "Empty blocks"). */
    if (!forward)
    {
        static const char *const marker[] = {"blankline"};
        size_t call = LITRYN_SYNTAX_NONE;
        litryn_syntax_node_info info = {0};
        bool alone = false;
        char name[GENERAL_NAME];
        r = call_at(&c, litryn_syntax_tree_root(syntax), at, true, &call, &info, &alone);
        if (r != LITRYN_OK ||
            (call != LITRYN_SYNTAX_NONE && name_is(name, command_name(&c, call, name), marker, 1)))
        {
            return r;
        }
    }
    return apart_at(&c, edge, forward, start, end, call_end, found);
}

/* Whether [from, to) holds a blank line, which separates two paragraphs. */
static bool blank_line_within(const general_context *c, size_t from, size_t to)
{
    size_t lines = 0;
    unsigned char b;
    unsigned char last = 0;
    for (size_t i = from; i < to && lines < 2 && byte_at(c, i, &b); ++i)
    {
        lines = blank(b) ? lines + (b == '\r' || (b == '\n' && last != '\r')) : 0;
        last = b;
    }
    return lines > 1;
}

litryn_result litryn_general_edit_empty_line(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, size_t *at)
{
    if (!source || !syntax || !at || start > end || end > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *at = SIZE_MAX;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    litryn_result r = path_of(&c, start, &path);
    if (r != LITRYN_OK || path.overflow)
    {
        return r;
    }
    size_t k = path.depth;
    while (k && path.at[k - 1].start >= start)
    {
        --k; /* Deleted with it. */
    }
    const size_t held = k;
    while (k && path.at[k - 1].kind == SCOPE_INLINE)
    {
        --k;
    }
    const bool wrapped = k < held;
    const scope *const own = k ? &path.at[k - 1] : NULL;
    if (!own || own->kind == SCOPE_LITERAL || end > own->close_start ||
        (!wrapped && blank_between(&c, own->open_end, start) &&
         blank_between(&c, end, own->close_start)))
    {
        return LITRYN_OK;
    }
    bool object = false;
    r = own->single || own->caption
            ? litryn_general_edit_held_call(source, revision, syntax, own->open_end,
                                            own->close_start, NULL, &object)
            : LITRYN_OK;
    *at = r != LITRYN_OK || object ? SIZE_MAX : wrapped ? path.at[k].start : start;
    return r;
}

litryn_result litryn_general_edit_enter_over(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, litryn_general_enter_over *out)
{
    if (!source || !syntax || !out || start > end || end > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_general_enter_over){0};
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path a;
    scope_path b;
    litryn_result r = path_of(&c, start, &a);
    r = r == LITRYN_OK ? path_of(&c, end, &b) : r;
    if (r != LITRYN_OK || a.overflow || b.overflow)
    {
        return r;
    }
    size_t k = a.depth;
    while (k && a.at[k - 1].kind == SCOPE_INLINE)
    {
        --k;
    }
    if (!k || k > b.depth || a.at[k - 1].node != b.at[k - 1].node)
    {
        return LITRYN_OK;
    }
    const scope *own = &a.at[k - 1];
    out->caption = own->caption;
    if (own->literal || own->close_start == own->end || start == end ||
        !(own->single || own->caption || own->item))
    {
        return LITRYN_OK;
    }
    /* The wrappers holding the range's text alone go with it. */
    for (size_t i = a.depth; i > k && blank_between(&c, a.at[i - 1].open_end, start); --i)
    {
        start = a.at[i - 1].start;
    }
    for (size_t i = b.depth; i > k && blank_between(&c, end, b.at[i - 1].close_start); --i)
    {
        end = b.at[i - 1].end;
    }
    out->whole =
        blank_between(&c, own->open_end, start) && blank_between(&c, end, own->close_start);
    out->start = start;
    out->end = end;
    return LITRYN_OK;
}

litryn_result litryn_general_edit_empty_block(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              litryn_general_empty_block *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_general_empty_block){0};
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    const litryn_result r = path_of(&c, at, &path);
    if (r != LITRYN_OK || path.overflow || !path.depth)
    {
        return r;
    }
    size_t k = path.depth - 1;
    const scope *own = &path.at[k];
    if (!blank_between(&c, own->open_end, own->close_start))
    {
        return LITRYN_OK;
    }
    if (!own->flow)
    {
        return LITRYN_OK;
    }
    /* With it go the blocks around it that hold nothing else. */
    while (k && path.at[k - 1].flow &&
           blank_between(&c, path.at[k - 1].open_end, path.at[k].start) &&
           blank_between(&c, path.at[k].end, path.at[k - 1].close_start))
    {
        --k;
    }
    const size_t start = path.at[k].start;
    const size_t end = path.at[k].end;
    const size_t floor = k ? path.at[k - 1].open_end : 0;
    const size_t limit = k ? path.at[k - 1].close_start : c.length;
    const size_t after = skip_blank(&c, end, limit);
    size_t before = start;
    unsigned char b;
    while (before > floor && byte_at(&c, before - 1, &b) && blank(b))
    {
        --before;
    }
    /* Between what stands on either side one blank line stays, the one after the block, else the
     * one before, else one is written; none is needed at the text's start or end. */
    const bool follows = before == floor || (after != limit && !blank_line_within(&c, end, after));
    const bool parted = before == floor || blank_line_within(&c, before, start);
    out->paragraph = true;
    out->separate = follows && !parted;
    out->start = follows && parted ? start : before;
    out->end = follows ? after : end;
    return LITRYN_OK;
}

litryn_result litryn_general_edit_vacant(const litryn_source *source, litryn_u64 revision,
                                         const litryn_syntax_tree *syntax, size_t at, bool shapes,
                                         size_t *place, bool *own)
{
    if (!source || !syntax || !place || !own || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *place = at;
    *own = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    litryn_result r = path_of(&c, at, &path);
    if (r != LITRYN_OK || path.overflow || !path.depth)
    {
        return r;
    }
    const scope *body = &path.at[path.depth - 1];
    const bool blank = blank_between(&c, body->open_end, body->close_start);
    if (body->literal || (!blank && (!shapes || !blank_between(&c, at, body->close_start))))
    {
        return LITRYN_OK;
    }
    char name[GENERAL_NAME];
    const size_t n = command_name(&c, body->node, name);
    static const char *const flows[] = {"paginate"};
    size_t line;
    r = litryn_form_vacant_line(source, revision, blank ? body->open_end : at, body->close_start,
                                &line, own);
    *own |= name_is(name, n, flows, 1);
    *place = *own ? line : at;
    return r;
}

/* Whether a line of the body opening at `open` starts at `at`, past spaces. */
static bool starts_line(const general_context *c, size_t open, size_t at)
{
    unsigned char x = 0;
    while (at > open && byte_at(c, at - 1, &x) && (x == ' ' || x == '\t'))
    {
        --at;
    }
    return at > open && byte_at(c, at - 1, &x) && blank(x);
}

litryn_result litryn_general_edit_object_place(const litryn_source *source, litryn_u64 revision,
                                               const litryn_syntax_tree *syntax, size_t at,
                                               bool first, litryn_form_spot *out, bool *literal)
{
    if (!source || !syntax || !out || !literal || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_form_spot){.at = at};
    *literal = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    const litryn_result r = path_of(&c, at, &path);
    if (r != LITRYN_OK || path.overflow)
    {
        return r;
    }
    /* Out of the commands it opens: a heading holds no object before its words. */
    size_t depth = path.depth;
    for (; depth; --depth)
    {
        const scope *s = &path.at[depth - 1];
        const bool opens =
            s->literal ? out->at == s->open_end : blank_between(&c, s->open_end, out->at);
        if (!opens || !(s->literal || (first && (s->kind == SCOPE_INLINE || s->flow))))
        {
            break;
        }
        out->at = s->start;
    }
    const scope *body = depth ? &path.at[depth - 1] : NULL;
    *literal = body && body->literal;
    if (!first || !body || body->literal || body->kind != SCOPE_BLOCK)
    {
        return LITRYN_OK;
    }
    char name[GENERAL_NAME];
    const size_t n = command_name(&c, body->node, name);
    static const char *const flows[] = {"paginate"};
    static const char *const bodies[] = {"item", "block", "quote"};
    out->deeper = name_is(name, n, bodies, sizeof(bodies) / sizeof(*bodies));
    out->own = out->deeper ? starts_line(&c, body->open_end, out->at) : name_is(name, n, flows, 1);
    if (!out->own || !blank_between(&c, out->at, body->close_start))
    {
        return LITRYN_OK;
    }
    /* Last in a text with no words: its first line holding nothing. */
    bool lines;
    const size_t from = blank_between(&c, body->open_end, out->at) ? body->open_end : out->at;
    return litryn_form_vacant_line(source, revision, from, body->close_start, &out->at, &lines);
}

/* Whether a join over [from, to) below `id` would take what it may not: a call that is a thing of
 * its own, a figure's, a table's or a spread's edge, or text: any when the range is `broken` by a
 * blank line, more than one character when not. */
static litryn_result held_call_within(const general_context *c, size_t id, size_t from, size_t to,
                                      bool broken, bool *out)
{
    for (size_t child = child_reaching(c, id, from); child != LITRYN_SYNTAX_NONE && !*out;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK || info.start >= to)
        {
            return r;
        }
        const size_t e = info.start + info.length;
        if (e <= from || info.kind == LITRYN_SYNTAX_TOKEN || in_free(c, info.start, e))
        {
            continue;
        }
        if (info.kind == LITRYN_SYNTAX_RAW_CONTENT)
        {
            /* Text a key would take besides the character beside the caret, as where a body a
             * missing brace left open is read as markup between two paragraphs. Bytes past ASCII
             * in a row count once: they may be one grapheme, or a malformed run's one stand-in. */
            size_t shown = 0;
            unsigned char b;
            unsigned char last = 0;
            for (size_t i = info.start > from ? info.start : from; i < e && i < to; ++i)
            {
                if (!byte_at(c, i, &b))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                shown += !blank(b) && (b < 0x80 || last < 0x80);
                last = b;
            }
            *out = shown > (broken ? 0 : 1);
            continue;
        }
        const bool whole = from <= info.start && e <= to &&
                           (info.kind == LITRYN_SYNTAX_CONSTRUCT ||
                            info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT);
        if (whole && info.start == from && e == to)
        {
            /* The range's own call, unless it holds text of its own (a spread, a figure with
             * its caption): an object or a field goes whole. */
            r = holds_prose(c, child, out);
            if (r != LITRYN_OK)
            {
                return r;
            }
            continue;
        }
        if (whole)
        {
            /* A text atom (`\blankline`, `\break`, `\space`…), an inline scope, a `\verb`, a
             * field or a note's mark is part of the text it joins; any other call is a thing of
             * its own. */
            static const char *const inline_calls[] = {
                "blankline", "break",       "space",      "newline",  "tab",     "verb",
                "ref",       "page-number", "page-count", "footnote", "endnote", "today"};
            char name[GENERAL_NAME];
            const size_t n = command_name(c, child, name);
            *out = !name_is(name, n, inline_calls, sizeof(inline_calls) / sizeof(*inline_calls)) &&
                   !name_is(name, n, inline_names, sizeof(inline_names) / sizeof(*inline_names));
            continue;
        }
        /* Its first or last byte in the range, the call not whole in it. */
        const bool crossed = (info.start >= from && info.start < to) || (e > from && e <= to);
        if (crossed && (info.kind == LITRYN_SYNTAX_CONSTRUCT ||
                        info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT))
        {
            /* A join reaching through a figure's, a table's or a spread's edge would bring text
             * into it or out of it (a paragraph after a figure into its caption). */
            static const char *const own[] = {"figure", "table", "spread", "page", "group"};
            char name[GENERAL_NAME];
            const size_t n = command_name(c, child, name);
            if (name_is(name, n, own, sizeof(own) / sizeof(*own)))
            {
                *out = true;
                continue;
            }
        }
        r = held_call_within(c, child, from, to, broken, out);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_general_edit_held_call(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, const litryn_vector *free, bool *found)
{
    if (!source || !syntax || !found || from > to || to > litryn_source_length(source))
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
                               .length = litryn_source_length(source),
                               .free = free};
    /* The range one call fills alone, spacing aside, is that call's (the object or field beside
     * the caret, taken whole): it holds no other. */
    size_t start = from;
    size_t end = to;
    unsigned char b;
    while (start < end && byte_at(&c, start, &b) && blank(b))
    {
        ++start;
    }
    while (end > start && byte_at(&c, end - 1, &b) && blank(b))
    {
        --end;
    }
    return held_call_within(&c, litryn_syntax_tree_root(syntax), start, end,
                            blank_line_within(&c, from, to), found);
}

litryn_result litryn_general_edit_ends_paragraph(const litryn_source *source, litryn_u64 revision,
                                                 const litryn_syntax_tree *syntax, size_t at,
                                                 bool *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    const litryn_result r = path_of(&c, at, &path);
    size_t depth = r == LITRYN_OK && !path.overflow ? path.depth : 0;
    for (; depth > 1 && path.at[depth - 1].kind == SCOPE_INLINE &&
           blank_between(&c, at, path.at[depth - 1].close_start);
         --depth)
    {
        at = path.at[depth - 1].end;
    }
    size_t unused = 0;
    *out = depth && paragraph_right(&c, path.at[depth - 1].close_start, at, &unused);
    return r;
}

litryn_result litryn_general_edit_starts_item(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              const litryn_vector *free, bool *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source),
                               .free = free};
    scope_path path;
    const litryn_result r = path_of(&c, at, &path);
    for (size_t i = r == LITRYN_OK && !path.overflow ? path.depth : 0; i > 0 && !*out; --i)
    {
        const scope *s = &path.at[i - 1];
        at = before_free(&c, at);
        if ((s->kind != SCOPE_INLINE && !s->item) || !blank_between(&c, s->open_end, at))
        {
            break;
        }
        *out = s->item;
        at = s->start;
    }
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
    for (litryn_authored_handle h = litryn_authored_handle_null();
         r == LITRYN_OK && litryn_authored_result_next_node(authored, &h);)
    {
        litryn_authored_node_info info;
        r = litryn_authored_result_node(authored, h, &info);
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
    const general_context c = {
        g->allocator, g->source, g->revision, NULL, litryn_source_length(g->source), NULL};
    litryn_result r = g->margin ? append(out, g->margin, strlen(g->margin)) : LITRYN_OK;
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
    return r == LITRYN_OK && g->margin ? append(out, ")", 1) : r;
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
    litryn_vector before = {0};
    litryn_vector after = {0};
    litryn_result r = litryn_vector_init(&before, g->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&after, g->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? region_document(g, false, &before) : r;
    r = r == LITRYN_OK ? region_document(g, true, &after) : r;
    size_t old_problems = 0;
    size_t new_problems = 0;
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
    litryn_vector_destroy(&g->atoms);
    litryn_deallocate(g->allocator, g, sizeof(*g), _Alignof(litryn_general_edit));
}
