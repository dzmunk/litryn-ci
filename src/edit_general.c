#include "edit_general_internal.h"

#include "authored_plan.h"
#include "authored_wrapper.h"
#include "command_names.h"
#include "litryn/authored.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "source_form.h"
#include "syntax_internal.h"

#include <string.h>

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

static size_t previous_sibling(const general_context *c, size_t id)
{
    return litryn_syntax_previous_sibling(c->syntax, id);
}

static size_t last_child(const general_context *c, size_t id)
{
    return litryn_syntax_last_child(c->syntax, id);
}

size_t litryn_general_command_name(const general_context *c, size_t id, char name[GENERAL_NAME])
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

/* The part of a formatting command that opens its body: its brace, in one token with the name or,
 * where something stands between, in the next; or its literal group. Its name where it has none. */
static size_t body_opener(const general_context *c, size_t id)
{
    for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info part;
        unsigned char last = 0;
        if (node(c, child, &part) == LITRYN_OK &&
            (part.kind == LITRYN_SYNTAX_LITERAL ||
             (part.kind == LITRYN_SYNTAX_TOKEN && part.length &&
              byte_at(c, part.start + part.length - 1, &last) && last == '{')))
        {
            return child;
        }
    }
    return first_child(c, id);
}

bool litryn_general_scope_of(const general_context *c, size_t id,
                             const litryn_syntax_node_info *info, scope *out)
{
    const bool wrapper =
        info->kind == LITRYN_SYNTAX_STRONG || info->kind == LITRYN_SYNTAX_EMPHASIS ||
        info->kind == LITRYN_SYNTAX_STRIKE || info->kind == LITRYN_SYNTAX_UNDERLINE ||
        info->kind == LITRYN_SYNTAX_SUPERSCRIPT || info->kind == LITRYN_SYNTAX_SUBSCRIPT;
    size_t body = wrapper ? id : LITRYN_SYNTAX_NONE;
    scope_kind kind = SCOPE_INLINE;
    bool single = false, caption = false, item = false, flow = false, note = false;
    bool literal = false, maths = false;
    size_t open = LITRYN_SYNTAX_NONE;
    if (wrapper)
    {
        /* Its braces are its own; a literal group is a part of it. */
        litryn_syntax_node_info part;
        open = body_opener(c, id);
        literal = open != LITRYN_SYNTAX_NONE && node(c, open, &part) == LITRYN_OK &&
                  part.kind == LITRYN_SYNTAX_LITERAL;
        body = literal ? open : body;
    }
    else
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
        const size_t n = litryn_general_command_name(c, id, name);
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
    open = wrapper && !literal ? open : first_child(c, body);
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
    const size_t n = litryn_general_command_name(c, command, name);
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
        bool holds = litryn_general_scope_of(c, child, &info, &s);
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

litryn_result litryn_general_path_of(const general_context *c, size_t at, scope_path *out)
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
    const size_t n = litryn_general_command_name(c, id, name);
    return name_is(name, n, block_names, sizeof(block_names) / sizeof(*block_names));
}

litryn_result litryn_general_paragraph_end(const general_context *c, size_t content, size_t at,
                                           size_t *out)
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

bool litryn_general_bare_command_before(const general_context *c, size_t at)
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

/* The comments the deleted bytes [from, to) hold, each kept at the joined paragraph's end on a line
 * of its own, which starts with the spaces `indent`. */
static litryn_result kept_comments(const general_context *c, size_t id, size_t from, size_t to,
                                   span indent, litryn_vector *out, const unsigned char *ending,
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
            r = r == LITRYN_OK ? append_source(c, out, indent.start, indent.end) : r;
            r = r == LITRYN_OK ? append_source(c, out, info.start, end) : r;
        }
        else if (info.child_count)
        {
            r = kept_comments(c, child, from, to, indent, out, ending, ending_length);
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

/* Whether a scope from `from` on is prose written as a literal group: what changes its text is
 * planned with the group opened (litryn_general_edit_groups_open). */
static bool prose_group(const scope_path *p, size_t from)
{
    for (size_t i = from; i < p->depth; ++i)
    {
        if (p->at[i].literal && p->at[i].kind != SCOPE_LITERAL && p->at[i].kind != SCOPE_VERBATIM)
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

bool litryn_general_group_words(const general_context *c, size_t id, litryn_syntax_node_info *child)
{
    litryn_syntax_node_info command;
    scope s;
    if (child->kind != LITRYN_SYNTAX_LITERAL || node(c, id, &command) != LITRYN_OK ||
        !litryn_general_scope_of(c, id, &command, &s) || s.kind == SCOPE_LITERAL ||
        s.kind == SCOPE_VERBATIM)
    {
        return false;
    }
    size_t from;
    size_t to;
    payload_of(c, &s, &from, &to);
    child->start = from;
    child->length = to - from;
    return true;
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

/* The text [from, to) of the `\\verbatim` `owner` written as text shows it, its lines' shared
 * indentation left out: escaped as typing writes it, a line ending `\\newline`, a tab `\\tab`
 * (each ended by `()` where what follows needs it), two hyphens starting a line `\\--`. `left`: a
 * space stands before it; `line_start`: it starts a source line. */
static litryn_result listing_to_text(const general_context *c, const scope *owner, size_t from,
                                     size_t to, bool left, bool line_start, litryn_vector *out)
{
    size_t payload = 0;
    size_t payload_end = 0;
    size_t shown = to;
    size_t line = from;
    payload_of(c, owner, &payload, &payload_end);
    unsigned char x = 0;
    const size_t indent = verbatim_indent(c, payload, payload_end, &shown);
    while (line > payload && byte_at(c, line - 1, &x) && x != '\n' && x != '\r')
    {
        --line;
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
        else if (x == '\n' || x == '\r')
        {
            r = push_byte(&text, '\n');
            if (x == '\r' && byte_at(c, p + 1, &x) && x == '\n')
            {
                ++p;
            }
            line = p + 1;
        }
        else if (p - line < indent)
        {
            continue; /* The shared indentation, not shown. */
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
            r = encode_typed(out, t + piece, i - piece, piece == 0 && left, false, false);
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
            const size_t n = litryn_general_command_name(c, child, name);
            scope sc;
            if (n == 3 && !memcmp(name, "tab", 3))
            {
                r = push_byte(out, '\t');
            }
            else if (n == 4 && !memcmp(name, "verb", 4) &&
                     litryn_general_scope_of(c, child, &info, &sc) && sc.literal)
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
    return s->kind == SCOPE_BLOCK && line ? text : s->open_end;
}

/* A scope's header written again before what it keeps from `at`: a block's with the line ending
 * that sets its text on a line of its own, a `\\verbatim`'s with its opener's and the indentation
 * of `at`'s line, so its lines keep the indentation they share. */
static litryn_result reopen(const general_context *c, const scope *s, size_t at, litryn_vector *out)
{
    litryn_result r = append_source(c, out, s->start, opener_line(c, s));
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

/* The text the table cells' parts in [a, b) hold, as deletions in order: every row, cell and
 * separator stays, as do the spacing and comments between them and a caption the range starts or
 * ends in; a wrapper or call the range holds whole goes whole, and one it holds part of keeps its
 * header and closer. */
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
        if (litryn_general_scope_of(c, child, &info, &sc))
        {
            const bool cells = sc.kind == SCOPE_TABLE || sc.kind == SCOPE_ROW ||
                               sc.kind == SCOPE_CELL ||
                               (sc.caption && ((sc.open_end <= a && a <= sc.close_start) ||
                                               (sc.open_end <= b && b <= sc.close_start)));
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

/* Whether `[`, any `=` and `[` stand at offset `at` of edits[i]'s insert or past it
 * (planned_byte), which a command there would take as its body (LANGUAGE "12. Rules"). */
static bool literal_opener(const general_context *c, const litryn_general_edit *g, size_t i,
                           size_t at)
{
    int byte = planned_byte(c, g, i, at) == '[' ? '=' : -1;
    while (byte == '=')
    {
        byte = planned_byte(c, g, i, ++at);
    }
    return byte == '[';
}

/* Drops the name end of each atom the plan wrote where what follows it in the document the edits
 * make would not continue its name (litryn_edit_name_needs_end), the last first so each reads
 * what follows it as written; before brackets it would take as its body, the backslash that keeps
 * them text ends it. The bytes after it, the comments' and *caret (in that document) move with
 * it. */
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
        const bool literal = literal_opener(c, g, i, q + end);
        if (!literal &&
            litryn_edit_name_needs_end(next, next != '.' ? -1 : planned_byte(c, g, i, q + end + 1)))
        {
            continue;
        }
        const size_t cut = end - literal;
        bytes[q] = '\\';
        size_t at = e[i].start + (q - offsets[i]);
        for (size_t j = 0; j < i; ++j)
        {
            at += e[j].insert_length - e[j].delete_length;
        }
        memmove(bytes + q + literal, bytes + q + end, g->bytes.length - q - end);
        g->bytes.length -= cut;
        e[i].insert_length -= cut;
        for (size_t j = 0; j < g->edits.length; ++j)
        {
            offsets[j] -= offsets[j] > q ? cut : 0;
        }
        g->comment_start -= g->comment_start > q ? cut : 0;
        g->comment_end -= g->comment_end > q ? cut : 0;
        *caret = *caret > at + end || (*caret == at + end && !literal) ? *caret - cut
                 : *caret > at                                         ? at
                                                                       : *caret;
    }
}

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

bool litryn_general_comment_at(const general_context *c, size_t at, size_t comment[2])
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

/* Past the spaces, line endings and comments that start at `at`, up to `limit`. */
static size_t noted_end(const general_context *c, size_t at, size_t limit)
{
    size_t comment[2];
    at = blank_end(c, at);
    while (at < limit && litryn_general_comment_at(c, at, comment))
    {
        at = blank_end(c, comment[1]);
    }
    return at < limit ? at : limit;
}

/* The spaces and tabs that start the line `at` stands on in the body opening at `open`: none where
 * that line starts before the body. */
static span line_indent(const general_context *c, size_t open, size_t at)
{
    unsigned char x = 0;
    while (at > open && byte_at(c, at - 1, &x) && x != '\n' && x != '\r')
    {
        --at;
    }
    span out = {at, at};
    while (at > open && byte_at(c, out.end, &x) && (x == ' ' || x == '\t'))
    {
        ++out.end;
    }
    return out;
}

/* Those of the line the text at `at` goes on, `level` scopes of `p` deep: its own, or that of the
 * outermost command an edit closes there. A line that starts in a command which ends on it goes on
 * from the one that command starts on. */
static span level_indent(const general_context *c, const scope_path *p, size_t level, size_t at)
{
    scope_path line;
    at = level < p->depth ? p->at[level].start : at;
    for (;;)
    {
        const span out = line_indent(c, p->at[level - 1].open_end, at);
        if (litryn_general_path_of(c, out.start, &line) != LITRYN_OK || line.overflow ||
            line.depth <= level || line.at[level].start >= out.start || line.at[level].end > at)
        {
            return out;
        }
        at = line.at[level].start;
    }
}

bool litryn_general_notes_alone(const general_context *c, size_t from, size_t to, span *notes)
{
    size_t comment[2];
    *notes = (span){to, to};
    if (noted_end(c, from, to) != to)
    {
        return false;
    }
    const size_t last = blank_start(c, to);
    if (last > from && litryn_general_comment_at(c, last - 1, comment))
    {
        notes->start = blank_end(c, from);
        notes->end = line_end(c, comment[1]);
    }
    return true;
}

size_t litryn_general_noted_line(const general_context *c, const scope *body, size_t start,
                                 size_t end)
{
    span before;
    span after;
    if (start < body->open_end || end > body->close_start ||
        !litryn_general_notes_alone(c, body->open_end, start, &before) ||
        !litryn_general_notes_alone(c, end, body->close_start, &after))
    {
        return SIZE_MAX;
    }
    if (after.start < after.end)
    {
        return after.end;
    }
    /* The line ending after the text stands for the one before it that goes. */
    return before.start == before.end ? SIZE_MAX
           : before.end > start       ? line_end(c, end)
                                      : before.end;
}

/* Before the spaces, line endings and comments that end at `at`, down to `limit`. */
static size_t noted_start(const general_context *c, size_t at, size_t limit)
{
    size_t comment[2];
    at = blank_start(c, at);
    while (at > limit && litryn_general_comment_at(c, at - 1, comment))
    {
        at = blank_start(c, comment[0]);
    }
    return at > limit ? at : limit;
}

/* Whether the spans deleted from all[i] on, up to all[*last], take all the text of the cell all[i]
 * is in, the first of them there: *bare for a cell of a bare row, else that of a `\\cell` or the
 * table's caption, *cell. */
static bool cell_emptied(const general_context *c, const span *all, size_t count, size_t i,
                         bool *bare, size_t *last, scope *cell)
{
    scope_path path;
    if (litryn_general_path_of(c, all[i].start, &path) != LITRYN_OK || path.overflow || !path.depth)
    {
        return false;
    }
    *cell = path.at[path.depth - 1];
    *bare = cell->kind == SCOPE_ROW;
    *last = i;
    if (!*bare && cell->kind != SCOPE_CELL && !cell->caption)
    {
        return false;
    }
    const size_t left = noted_start(c, all[i].start, cell->open_end);
    size_t right = noted_end(c, all[i].end, cell->close_start);
    while (*last + 1 < count && all[*last + 1].start == right)
    {
        right = noted_end(c, all[++*last].end, cell->close_start);
    }
    unsigned char x = 0;
    return (left == cell->open_end || (*bare && byte_at(c, left - 1, &x) && x == '|' &&
                                       (!byte_at(c, left - 2, &x) || x != '\\'))) &&
           (right == cell->close_start || (*bare && byte_at(c, right, &x) && x == '|'));
}

/* Whether `at` starts a paragraph of the body opening at `open`: the body's edge or a blank line
 * before it, past spaces and comments' lines. *left is where the spaces on its line start. */
static bool paragraph_left(const general_context *c, size_t open, size_t at, size_t *left)
{
    unsigned char x = 0;
    while (at > open && byte_at(c, at - 1, &x) && (x == ' ' || x == '\t'))
    {
        --at;
    }
    *left = at;
    size_t lines = 0;
    size_t comment[2];
    while (at > open && lines < 2)
    {
        if (!byte_at(c, at - 1, &x))
        {
            return false;
        }
        if (blank(x))
        {
            lines += x == '\n' || (x == '\r' && !(byte_at(c, at, &x) && x == '\n'));
            --at;
        }
        else if (lines && litryn_general_comment_at(c, at - 1, comment))
        {
            at = comment[0]; /* With the line ending after it. */
            lines = 0;
        }
        else
        {
            return false;
        }
    }
    return true;
}

bool litryn_general_paragraph_right(const general_context *c, size_t close, size_t at,
                                    size_t *right)
{
    unsigned char x = 0;
    while (at < close && byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    *right = at;
    size_t lines = 0;
    size_t comment[2];
    while (at < close && lines < 2)
    {
        if (!byte_at(c, at, &x))
        {
            return false;
        }
        if (blank(x))
        {
            lines += x == '\n' || (x == '\r' && !(byte_at(c, at + 1, &x) && x == '\n'));
            ++at;
        }
        else if (litryn_general_comment_at(c, at, comment))
        {
            at = comment[1];
            lines -= lines != 0; /* The line ending after it is its own. */
        }
        else
        {
            return false;
        }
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
    return paragraph_left(c, open, start, &left) &&
           litryn_general_paragraph_right(c, close, end, &right) &&
           !(blank_between(c, open, left) && blank_between(c, right, close));
}

/* Whether a deletion of [a, b) leaves no text of the paragraph its ends' texts join in, in a body
 * whose empty paragraph is written `\\blankline`: not a heading's or a caption's. */
static bool empties_paragraph(const general_context *c, const scope_path *pa, const scope_path *pb,
                              size_t a, size_t b)
{
    size_t i = pa->depth;
    size_t k = pb->depth;
    for (; i > 1 && pa->at[i - 1].kind == SCOPE_INLINE && a == pa->at[i - 1].open_end; --i)
    {
        a = pa->at[i - 1].start;
    }
    for (; k > 1 && pb->at[k - 1].kind == SCOPE_INLINE && b == pb->at[k - 1].close_start; --k)
    {
        b = pb->at[k - 1].end;
    }
    size_t unused = 0;
    return i && k && !pa->at[i - 1].single && !pa->at[i - 1].caption &&
           paragraph_left(c, pa->at[i - 1].open_end, a, &unused) &&
           litryn_general_paragraph_right(c, pb->at[k - 1].close_start, b, &unused);
}

static const char *const endings[] = {"\n", "\r\n", "\r"};

/* A caret at `at` with no more text of its paragraph after it: where the text before it ends, in
 * the inline commands that end there, if nothing but comments stands between, whose lines show
 * nothing. */
static size_t text_end(const general_context *c, size_t at)
{
    size_t comment[2];
    size_t end = blank_start(c, at);
    while (end && litryn_general_comment_at(c, end - 1, comment))
    {
        at = end = blank_start(c, comment[0]);
    }
    scope_path path;
    while (at == end && at && litryn_general_path_of(c, at - 1, &path) == LITRYN_OK &&
           !path.overflow && path.depth && path.at[path.depth - 1].kind == SCOPE_INLINE &&
           path.at[path.depth - 1].end == at && path.at[path.depth - 1].close_start < at)
    {
        at = end = path.at[path.depth - 1].close_start;
    }
    return at;
}

/* Where the text goes on from `at`: past the comments that stand there. */
static size_t text_start(const general_context *c, size_t at)
{
    size_t comment[2];
    size_t start = blank_end(c, at);
    while (litryn_general_comment_at(c, start, comment))
    {
        at = start = blank_end(c, comment[1]);
    }
    return at;
}

/* A deletion [*a, *b) of all that its line holds takes the line too: with the line ending after it
 * where text or a comment goes on there, or with the one before it at the end of its body, which
 * closes at `close`, and where only a comment stands before it. Where the edit writes something of
 * a command there (`written`), no comment's line goes. */
static void blank_line(const general_context *c, size_t close, bool written, size_t *a, size_t *b)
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
    const bool note = goes_on ? litryn_general_comment_at(c, next, comment)
                              : follows && litryn_general_comment_at(c, left - 1, comment);
    if (note && written)
    {
        return;
    }
    if (goes_on && (follows || note))
    {
        *b = right;
    }
    else if (!goes_on && follows && (next == close || note))
    {
        *a = above;
        *b = line;
    }
}

/* Whether the edit of a range from `at` leaves one of the inline commands round it, those below
 * `common`, with text of its own, whose brace it writes there. */
static bool brace_written(const scope_path *path, size_t common, size_t at, bool after)
{
    size_t depth = path->depth;
    while (depth > common &&
           at == (after ? path->at[depth - 1].close_start : path->at[depth - 1].open_end))
    {
        --depth;
        at = after ? path->at[depth].end : path->at[depth].start;
    }
    return depth > common;
}

/* Whether the source at `at` is prose: no comment's, nor of a literal body. */
static bool prose_at(const general_context *c, size_t at)
{
    bool prose = true;
    litryn_syntax_node_info info;
    for (size_t id = child_reaching(c, 0, at + 1);
         id != LITRYN_SYNTAX_NONE && node(c, id, &info) == LITRYN_OK && info.start <= at;
         id = child_reaching(c, id, at + 1))
    {
        prose = prose && info.kind != LITRYN_SYNTAX_COMMENT &&
                info.kind != LITRYN_SYNTAX_LITERAL_PAYLOAD;
    }
    return prose;
}

/* The edits of `g` as the planners' checks read them. */
static litryn_result plan_read(const litryn_general_edit *g, litryn_vector *plan)
{
    litryn_result r = LITRYN_OK;
    litryn_vector_clear(plan);
    for (size_t i = 0; r == LITRYN_OK && i < g->edits.length; ++i)
    {
        const litryn_source_edit *const e = (const litryn_source_edit *)g->edits.data + i;
        const litryn_authored_plan_edit same = {.start = e->start,
                                                .delete_length = e->delete_length,
                                                .insert = (const unsigned char *)g->bytes.data +
                                                          ((const size_t *)g->offsets.data)[i],
                                                .insert_length = e->insert_length};
        r = litryn_vector_append(plan, &same, 1);
    }
    return r;
}

/* Where two hyphens of the text that g->edits[i] brings to the start of a line begin
 * (litryn_edit_comment_opener), of its insert or, *within SIZE_MAX, of the source: SIZE_MAX both
 * for none. Those of a comment stood at one. */
static litryn_result opener_made(const general_context *c, const litryn_general_edit *g,
                                 const litryn_vector *plan, size_t i, size_t *within, size_t *at)
{
    const litryn_authored_plan_edit *const e = (const litryn_authored_plan_edit *)plan->data + i;
    const size_t offset = ((const size_t *)g->offsets.data)[i];
    litryn_authored_edit_measurement work = {0};
    bool found = false;
    bool shieldable = false;
    size_t before = 0;
    size_t after = 0;
    *within = *at = SIZE_MAX;
    const litryn_result r =
        litryn_edit_comment_opener(c->source, c->syntax, plan->data, plan->length, i, &found,
                                   &shieldable, &before, &after, &work);
    if (r != LITRYN_OK || !found || !shieldable)
    {
        return r;
    }
    if (before)
    {
        const size_t start = e->start - before;
        const bool kept = !i || e[-1].start + e[-1].delete_length <= start;
        *at = kept && prose_at(c, start) ? start : *at;
    }
    else if (after < e->insert_length)
    {
        const bool comment = offset + after >= g->comment_start && offset + after < g->comment_end;
        *within = !g->pasted && !comment && prose_at(c, e->start) ? after : *within;
    }
    else
    {
        const size_t start = e->start + e->delete_length + (after - e->insert_length);
        const bool kept = i + 1 == plan->length || start < e[1].start;
        *at = kept && prose_at(c, start) ? start : *at;
    }
    return r;
}

/* A backslash of the plan's own at the place `at` of the source, as an edit there. *place is where
 * it stands in the document the edits make. */
static litryn_result escape_there(litryn_general_edit *g, size_t at, size_t *place)
{
    const size_t offset = g->bytes.length;
    const litryn_source_edit own = {.start = at, .insert_length = 1};
    litryn_result r = append(&g->bytes, "\\", 1);
    r = r == LITRYN_OK ? litryn_vector_append(&g->edits, &own, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&g->offsets, &offset, 1) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_edit *const e = g->edits.data;
    size_t *const offsets = g->offsets.data;
    size_t k = g->edits.length - 1;
    for (; k && e[k - 1].start + e[k - 1].delete_length > at; --k)
    {
        e[k] = e[k - 1];
        offsets[k] = offsets[k - 1];
    }
    e[k] = own;
    offsets[k] = offset;
    *place = at;
    for (size_t j = 0; j < k; ++j)
    {
        *place += e[j].insert_length - e[j].delete_length;
    }
    return r;
}

/* One at `within` in what g->edits[i] inserts. */
static litryn_result escape_within(litryn_general_edit *g, size_t i, size_t within, size_t *place)
{
    const litryn_result r = append(&g->bytes, "\\", 1);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_edit *const e = g->edits.data;
    size_t *const offsets = g->offsets.data;
    unsigned char *const bytes = g->bytes.data;
    const size_t q = offsets[i] + within;
    memmove(bytes + q + 1, bytes + q, g->bytes.length - 1 - q);
    bytes[q] = '\\';
    *place = e[i].start + within;
    for (size_t j = 0; j < g->edits.length; ++j)
    {
        *place += j < i ? e[j].insert_length - e[j].delete_length : 0;
        offsets[j] += offsets[j] > q;
    }
    ++e[i].insert_length;
    g->comment_start += g->comment_start > q;
    g->comment_end += g->comment_end > q;
    return r;
}

/* Two hyphens that come to stand first on their line would open a comment, and brackets that come
 * to follow a command be its body (FRONTEND "Comments and Lua", LANGUAGE "12. Rules"): a backslash
 * before them keeps them text. *caret, in the document the edits make, stays before it. */
static litryn_result shield_openers(const general_context *c, litryn_general_edit *g, size_t *caret)
{
    litryn_vector plan;
    litryn_result r = litryn_vector_init(&plan, c->allocator, sizeof(litryn_authored_plan_edit),
                                         _Alignof(litryn_authored_plan_edit));
    r = r == LITRYN_OK ? plan_read(g, &plan) : r;
    for (size_t i = plan.length; r == LITRYN_OK && i-- > 0;)
    {
        size_t within;
        size_t at;
        size_t place = SIZE_MAX;
        r = opener_made(c, g, &plan, i, &within, &at);
        if (r == LITRYN_OK && at == SIZE_MAX && within == SIZE_MAX)
        {
            const litryn_source_edit *const e = (const litryn_source_edit *)g->edits.data + i;
            litryn_authored_edit_measurement work = {0};
            r = litryn_edit_literal_join(c->source, c->syntax, plan.data, plan.length, i, &at,
                                         &work);
            within = at == e->start && e->insert_length ? 0 : SIZE_MAX;
            at = within ? at : SIZE_MAX;
        }
        if (r == LITRYN_OK && at != SIZE_MAX)
        {
            r = escape_there(g, at, &place);
        }
        else if (r == LITRYN_OK && within != SIZE_MAX)
        {
            r = escape_within(g, i, within, &place);
        }
        if (r == LITRYN_OK && place != SIZE_MAX)
        {
            *caret += *caret > place;
            r = plan_read(g, &plan);
        }
    }
    litryn_vector_destroy(&plan);
    return r;
}

/* The plan's edits, in order, with the check's region: the children of the body of the scope
 * pa->at[level - 1] the edits reach, and the caret after them. */
static litryn_result commit_plan(const general_context *c, const scope_path *pa, size_t level,
                                 const planned_edit *edits, size_t count, size_t caret,
                                 litryn_authored_edit_affinity affinity,
                                 litryn_authored_edit_post_kind post_kind, litryn_general_edit *g,
                                 bool *planned)
{
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; i < count; ++i)
    {
        if (i && edits[i].start < edits[i - 1].end)
        {
            return LITRYN_OK; /* Not disjoint: not planned. */
        }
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
    r = shield_openers(c, g, &caret);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The check's region: the children of the common scope's body the edits reach. */
    const scope *holder = &pa->at[level - 1];
    litryn_source_edit *const all = g->edits.data;
    const size_t first = all[0].start;
    const size_t last = all[g->edits.length - 1].start + all[g->edits.length - 1].delete_length;
    size_t region_start = first;
    size_t region_end = first;
    size_t unused = 0;
    const bool vacant = first == holder->open_end && last == holder->close_start && first == last;
    r = vacant ? LITRYN_OK : region_child(c, holder->body, first, false, &region_start, &unused);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* An edit at the body's end: from the child it follows. */
        r = region_child(c, holder->body, first, true, &region_start, &unused);
    }
    if (r == LITRYN_OK && !vacant)
    {
        r = region_child(c, holder->body, last, true, &unused, &region_end);
        if (r == LITRYN_ERROR_INVALID_ARGUMENT && !all[g->edits.length - 1].delete_length)
        {
            r = region_child(c, holder->body, last, false, &unused, &region_end);
        }
    }
    if (r != LITRYN_OK)
    {
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    region_end = region_end < last ? last : region_end;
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
    const litryn_vector *bytes = &g->bytes;
    const size_t *offsets = g->offsets.data;
    for (size_t i = 0; i < g->edits.length; ++i)
    {
        all[i].insert =
            all[i].insert_length ? (const unsigned char *)bytes->data + offsets[i] : NULL;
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

/* The deletions `all` of the text of a table's cells (table_spans) as planned edits, what is typed,
 * `typed` bytes from `text`, where the range starts at `a`, in the first of them or alone. A cell
 * left with no text keeps a caret: a bare one, which has none, is written `\\cell{}`. *caret is
 * after the text typed, or in the cell the range starts in, `own`, where that is empty then,
 * *vacant. */
static litryn_result cleared_cells(const general_context *c, const scope *own, const span *all,
                                   size_t count, size_t a, size_t text, size_t typed,
                                   litryn_vector *bytes, litryn_vector *plan, size_t *caret,
                                   bool *vacant)
{
    static const char empty[] = "\\cell{}";
    /* Where the range starts, or the start of a wrapper it empties there. */
    const size_t at = count && all[0].start < a ? all[0].start : a;
    const bool carried = count && all[0].start == at;
    *caret = at + typed;
    *vacant = !typed && blank_between(c, own->open_end, own->close_start);
    litryn_result r = LITRYN_OK;
    if (typed && !carried)
    {
        const planned_edit lone = {at, at, text, typed};
        r = litryn_vector_push(plan, &lone, sizeof(lone));
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const bool holds = typed && carried && i == 0;
        const bool starts = carried && i == 0;
        bool bare = false;
        size_t last = i;
        scope cell;
        const bool emptied = cell_emptied(c, all, count, i, &bare, &last, &cell);
        planned_edit e = {all[i].start, all[i].end, holds ? text : bytes->length,
                          holds ? typed : 0};
        /* Its paragraphs go as one, and with nothing typed the lines round them. */
        for (; emptied && i < last && blank_between(c, all[i].end, all[i + 1].start); ++i)
        {
            e.end = all[i + 1].end;
        }
        if (emptied && !holds && !bare)
        {
            e.start = blank_between(c, cell.open_end, e.start) ? cell.open_end : e.start;
            e.end = blank_between(c, e.end, cell.close_start) ? cell.close_start : e.end;
        }
        else if (emptied && !holds)
        {
            r = append(bytes, empty, sizeof(empty) - 1);
            e.length = bytes->length - e.offset;
        }
        r = r == LITRYN_OK ? litryn_vector_push(plan, &e, sizeof(e)) : r;
        if (emptied && !holds && starts)
        {
            *vacant = true;
            *caret = e.start + (bare ? sizeof(empty) - 2 : 0);
        }
    }
    return r;
}

/* Delete, Backspace, typing or Enter over a range from one table cell to another of one table,
 * pa->at[table - 1] (EDITING "Clearing cells"): the cells' text goes and the table stays; what is
 * typed (Enter: a line break) goes into the first cell, where the range starts. */
static litryn_result plan_clear(const general_context *c, const scope_path *pa, size_t table,
                                size_t a, size_t b, const unsigned char *text, size_t length,
                                bool line_break, litryn_general_edit *g, bool *planned)
{
    litryn_vector spans = {0};
    litryn_vector plan = {0};
    litryn_result r = litryn_vector_init(&spans, c->allocator, sizeof(span), _Alignof(span));
    r = r == LITRYN_OK
            ? litryn_vector_init(&plan, c->allocator, sizeof(planned_edit), _Alignof(planned_edit))
            : r;
    size_t count = 0;
    r = r == LITRYN_OK ? table_spans(c, pa->at[table - 1].body, a, b, &spans, &count) : r;
    if (r == LITRYN_OK && length)
    {
        r = append_typed(g, text, length, false, false, pa->at[pa->depth - 1].kind == SCOPE_ROW);
    }
    else if (r == LITRYN_OK && line_break)
    {
        r = atom(g, "\\newline");
    }
    size_t caret = 0;
    bool vacant = false;
    r = r == LITRYN_OK ? cleared_cells(c, &pa->at[pa->depth - 1], spans.data, count, a, 0,
                                       g->bytes.length, &g->bytes, &plan, &caret, &vacant)
                       : r;
    *planned = r == LITRYN_OK && !plan.length; /* The range holds no text: nothing to delete. */
    if (r == LITRYN_OK && plan.length)
    {
        r = commit_plan(
            c, pa, table - 1, plan.data, plan.length, caret,
            vacant ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
            vacant ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START : LITRYN_AUTHORED_EDIT_POST_TEXT, g,
            planned);
    }
    litryn_vector_destroy(&plan);
    litryn_vector_destroy(&spans);
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}

/* Moves the cut `at` on one side of an Enter out of the inline commands it leaves no text in there,
 * which stay whole on the other side or go: how many scopes are still round it, `least` or more. */
static size_t cut_past(const scope_path *p, size_t least, bool after, size_t *at)
{
    size_t depth = p->depth;
    for (; depth > least && p->at[depth - 1].kind == SCOPE_INLINE && !p->at[depth - 1].note &&
           *at == (after ? p->at[depth - 1].close_start : p->at[depth - 1].open_end);
         --depth)
    {
        *at = after ? p->at[depth - 1].end : p->at[depth - 1].start;
    }
    return depth;
}

static litryn_result plan_edits(const general_context *c, size_t a, size_t b,
                                const unsigned char *text, size_t length,
                                litryn_general_edit_kind kind,
                                litryn_authored_edit_line_ending ending, bool apart,
                                litryn_general_edit *g, bool *planned);

/* Delete, Backspace, typing or Enter over a range with an end in a table's cell and the other
 * outside that table (EDITING "The general edit"): the cells' text in the range is cleared as
 * between two cells, and the text outside the tables is edited as a range of its own, no paragraph
 * joined to a table's. What is typed (Enter: a line break in a cell) goes where the range starts.
 */
static litryn_result plan_across(const general_context *c, const scope_path *pa,
                                 const scope_path *pb, size_t common, size_t a, size_t b,
                                 const unsigned char *text, size_t length,
                                 litryn_general_edit_kind kind,
                                 litryn_authored_edit_line_ending ending, litryn_general_edit *g,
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
    /* The text outside: past the table the range starts in, and past the blocks that end after
     * it, to the end of what stands before the one it ends in. */
    size_t from = a;
    size_t to = b;
    size_t past = a;
    size_t next = b;
    size_t limit = a;
    for (size_t k = ta; in_a && k >= common && (k == ta || from == limit); --k)
    {
        limit = k == common ? b : pa->at[k - 1].close_start;
        past = pa->at[k].end;
        from = noted_end(c, past, limit);
    }
    for (size_t k = tb; in_b && k >= common && (k == tb || to == limit); --k)
    {
        limit = k == common ? from : pb->at[k - 1].open_end;
        next = pb->at[k].start;
        to = noted_start(c, next, limit);
    }
    const bool split = kind == LITRYN_GENERAL_EDIT_SPLIT;
    size_t level = common;
    size_t caret = a;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_edit_post_kind post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    litryn_result r = LITRYN_OK;
    if (from < to || (!in_a && (length || split)))
    {
        /* What stands after a table has no paragraph to join: it keeps its own blocks. */
        r = in_a ? plan_edits(c, past, next, NULL, 0, LITRYN_GENERAL_EDIT_REPLACE, ending, true, g,
                              planned)
                 : plan_edits(c, from, to, text, length, kind, ending, false, g, planned);
        if (r != LITRYN_OK || !*planned || !g->edits.length)
        {
            return r;
        }
        *planned = false;
        level = g->header_count < level ? g->header_count : level;
        caret = g->post.start;
        affinity = g->post.start_affinity;
        post_kind = g->post.kind;
        litryn_vector_clear(&g->atoms);
    }
    /* The edits in order: the first table's cells, the text between, the last table's cells. */
    litryn_vector spans = {0};
    litryn_vector plan = {0};
    r = litryn_vector_init(&spans, c->allocator, sizeof(span), _Alignof(span));
    r = r == LITRYN_OK
            ? litryn_vector_init(&plan, c->allocator, sizeof(planned_edit), _Alignof(planned_edit))
            : r;
    bool vacant = false;
    size_t count = 0;
    if (r == LITRYN_OK && in_a)
    {
        const size_t typed = g->bytes.length;
        r = length  ? append_typed(g, text, length, c->hides && c->hides[0], true,
                                   pa->at[pa->depth - 1].kind == SCOPE_ROW)
            : split ? atom(g, "\\newline")
                    : r;
        r = r == LITRYN_OK
                ? table_spans(c, pa->at[ta].body, a, pa->at[ta].close_start, &spans, &count)
                : r;
        r = r == LITRYN_OK
                ? cleared_cells(c, &pa->at[pa->depth - 1], spans.data, count, a, typed,
                                g->bytes.length - typed, &g->bytes, &plan, &caret, &vacant)
                : r;
        affinity = vacant ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        post_kind =
            vacant ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START : LITRYN_AUTHORED_EDIT_POST_TEXT;
    }
    const litryn_source_edit *const outer = g->edits.data;
    for (size_t i = 0; r == LITRYN_OK && i < g->edits.length; ++i)
    {
        const planned_edit e = {outer[i].start, outer[i].start + outer[i].delete_length,
                                ((const size_t *)g->offsets.data)[i], outer[i].insert_length};
        r = litryn_vector_push(&plan, &e, sizeof(e));
    }
    if (r == LITRYN_OK && in_b)
    {
        size_t unused = 0;
        litryn_vector_clear(&spans);
        r = table_spans(c, pb->at[tb].body, pb->at[tb].open_end, b, &spans, &count);
        r = r == LITRYN_OK
                ? cleared_cells(c, &pb->at[pb->depth - 1], spans.data, count, pb->at[tb].open_end,
                                0, 0, &g->bytes, &plan, &unused, &vacant)
                : r;
    }
    *planned = r == LITRYN_OK && !plan.length; /* The range holds no text: nothing to delete. */
    if (r == LITRYN_OK && plan.length)
    {
        litryn_vector_clear(&g->edits);
        litryn_vector_clear(&g->offsets);
        r = commit_plan(c, pa, level, plan.data, plan.length, caret, affinity, post_kind, g,
                        planned);
    }
    litryn_vector_destroy(&plan);
    litryn_vector_destroy(&spans);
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
    if ((s->kind != SCOPE_BLOCK && s->kind != SCOPE_VERBATIM) || line == s->open_end ||
        !byte_at(c, line - 1, &x) || !blank(x))
    {
        return s->close_start;
    }
    const bool feed = x == '\n';
    --line;
    return line - (feed && line > s->open_end && byte_at(c, line - 1, &x) && x == '\r');
}

/* Whether the scopes of `path` from `level` in hold nothing but blanks before `at`, or, `after`,
 * past it. */
static bool blank_past(const general_context *c, const scope_path *path, size_t level, size_t at,
                       bool after)
{
    size_t i = path->depth;
    for (; i > level; --i)
    {
        const scope *const s = &path->at[i - 1];
        if (!(after ? blank_between(c, at, s->close_start) : blank_between(c, s->open_end, at)))
        {
            break;
        }
        at = after ? s->end : s->start;
    }
    return i == level;
}

/* What Enter leaves of the text on one side of it. */
typedef enum side_kind
{
    SIDE_TEXT, /* Text. */
    SIDE_NONE, /* Nothing, in an item of a list that keeps others: an empty item. */
    SIDE_LINE, /* Nothing: an empty paragraph, in the block that keeps more. */
    SIDE_ENDS  /* Nothing, beside the comments that are all the body holds; before the break also in
                  an item, which ends with the paragraph before, its next one being the empty one. */
} side_kind;

/* That of one side, whose text ends (starts) at `at`, `depth` scopes deep. */
typedef struct enter_side
{
    side_kind kind;
    size_t depth;
    size_t at;
} enter_side;

/* Finds what is left of the side `out`, after the break or, not `after`, before it: the scopes of
 * `path` from `level` in that hold nothing more go with the text; `stays`, one of its own kind
 * stays, empty. */
static void side_left(const general_context *c, const scope_path *path, size_t level, bool after,
                      bool stays, enter_side *out)
{
    size_t depth = out->depth;
    size_t at = out->at;
    size_t unused = 0;
    for (; depth > level; --depth)
    {
        const scope *const s = &path->at[depth - 1];
        if (!(after ? blank_between(c, at, s->close_start) : blank_between(c, s->open_end, at)))
        {
            break;
        }
        const scope *const list = s->item && depth - 1 > level ? &path->at[depth - 2] : NULL;
        if ((stays && (s->flow || s->item)) ||
            (s->item && (!list || !(after ? blank_between(c, s->end, list->close_start)
                                          : blank_between(c, list->open_end, s->start)))))
        {
            *out = (enter_side){SIDE_NONE, depth, after ? s->close_start : s->open_end};
            return;
        }
        at = after ? s->end : s->start;
    }
    const scope *const s = &path->at[depth - 1];
    if (depth > level && (s->kind != SCOPE_BLOCK || s->literal))
    {
        return;
    }
    const size_t text = after ? at : before_free(c, at);
    if (!(after ? litryn_general_paragraph_right(c, s->close_start, at, &unused)
                : paragraph_left(c, s->open_end, text, &unused)))
    {
        return;
    }
    const bool ends =
        after ? noted_end(c, at, s->close_start) == s->close_start
              : text == at && (s->item || noted_start(c, at, s->open_end) == s->open_end);
    *out = (enter_side){depth > level && ends ? SIDE_ENDS : SIDE_LINE, depth,
                        depth > level && ends && !after ? blank_start(c, at) : at};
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
 * what it cannot hold, a table) leaves them apart, as Enter does, the typed text at the first's
 * end. */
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
    litryn_result r = litryn_general_path_of(c, a, &pa);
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
        if (depth && end > past &&
            litryn_general_paragraph_right(c, pa.at[depth - 1].close_start, end, &past))
        {
            a = b = past;
            r = litryn_general_path_of(c, a, &pa);
        }
    }
    r = r == LITRYN_OK ? litryn_general_path_of(c, b, &pb) : r;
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
            r = litryn_general_path_of(c, b, &pb);
            clamped = true;
        }
    }
    for (size_t k = split; k < pb.depth && !clamped; ++k)
    {
        if (pb.at[k].note && pb.at[k].open_end <= b && b <= pb.at[k].close_start)
        {
            a = pb.at[k].open_end;
            r = litryn_general_path_of(c, a, &pa);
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
    /* So does one at an end of the range that holds none but its text. */
    for (bool goes = kind == LITRYN_GENERAL_EDIT_REPLACE && !length; goes;)
    {
        goes = false;
        const scope *const first = &pa.at[pa.depth - 1];
        const scope *const last = &pb.at[pb.depth - 1];
        if (pa.depth > common && first->kind == SCOPE_INLINE && a == first->open_end)
        {
            a = first->start;
            --pa.depth;
            goes = true;
        }
        if (pb.depth > common && last->kind == SCOPE_INLINE && b == last->close_start)
        {
            b = last->end;
            --pb.depth;
            goes = true;
        }
    }
    /* A deletion leaving its line blank takes the line where the text goes on after it, which a
     * blank line would part, and beside a comment's line; the line of a paragraph it empties is
     * the empty paragraph's. */
    if (kind == LITRYN_GENERAL_EDIT_REPLACE && !length && !apart && a < b &&
        !empties_paragraph(c, &pa, &pb, a, b))
    {
        const size_t range[2] = {a, b};
        blank_line(c, pb.at[pb.depth - 1].close_start,
                   brace_written(&pa, common, a, false) || brace_written(&pb, common, b, true), &a,
                   &b);
        r = a != range[0] ? litryn_general_path_of(c, a, &pa) : r;
        r = r == LITRYN_OK && b != range[1] ? litryn_general_path_of(c, b, &pb) : r;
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
    if (table > 1 && (any_kind(&pa, common, SCOPE_ROW, SCOPE_CELL, SCOPE_TABLE) ||
                      any_kind(&pb, common, SCOPE_ROW, SCOPE_CELL, SCOPE_TABLE) ||
                      pa.at[common - 1].kind == SCOPE_ROW || pa.at[common - 1].kind == SCOPE_TABLE))
    {
        return plan_clear(c, &pa, table, a, b, text, length, kind == LITRYN_GENERAL_EDIT_SPLIT, g,
                          planned);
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
    if (prose_group(&pa, common) || prose_group(&pb, common))
    {
        return LITRYN_OK;
    }
    if (any_kind(&pa, common, SCOPE_TABLE, SCOPE_ROW, SCOPE_CELL) ||
        any_kind(&pb, common, SCOPE_TABLE, SCOPE_ROW, SCOPE_CELL))
    {
        return plan_across(c, &pa, &pb, common, a, b, text, length, kind, ending, g, planned);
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
    const bool literal_landing = pa.depth && pa.at[pa.depth - 1].literal;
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
         * later's opened again, a paragraph break between. A wrapper, heading or item with both
         * ends in its own text is split too, an item's rest the next item; so is one that keeps
         * nothing. A heading's rest stays in the item that holds both. */
        const bool one_text =
            (a_blocks == common && b_blocks == common) ||
            (blank_past(c, &pa, common - 1, a, false) && blank_past(c, &pb, common - 1, b, true));
        bool headed = false;
        while (!apart && level > 1 &&
               (pa.at[level - 1].kind == SCOPE_INLINE || pa.at[level - 1].single ||
                (pa.at[level - 1].item && one_text && !headed)))
        {
            --level;
            headed = headed || pa.at[level].single;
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
            empty_end =
                empty_end && litryn_general_paragraph_right(c, caption->close_start, to, &unused);
            size_t cut[2] = {a, b};
            const size_t closed = cut_past(&pa, k + 1, false, &cut[0]);
            const size_t opened = cut_past(&pb, k + 1, true, &cut[1]);
            planned_edit e = {cut[0], empty_end ? to : cut[1], bytes->length, 0};
            for (size_t i = closed; r == LITRYN_OK && i > k + 1; --i)
            {
                r = close_scope(c, &pa.at[i - 1], i == pa.depth ? left_spelled : NULL, true, bytes);
            }
            r = r == LITRYN_OK ? append_source(c, bytes, caption->close_start, caption->end) : r;
            r = r == LITRYN_OK ? append_source(c, bytes, figure->close_start, figure->end) : r;
            g->comment_start = bytes->length;
            r = r == LITRYN_OK ? kept_comments(c, pa.at[common - 1].body, e.start, e.end,
                                               level_indent(c, &pa, k - 1, a), bytes, le, le_length)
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
            for (size_t i = k + 1; r == LITRYN_OK && !empty_end && i < opened; ++i)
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
            /* A half the split leaves with no text is an empty paragraph, the scopes that hold
             * nothing more gone (EDITING "Enter in a heading or a list item"); an item's, or that
             * of two of one list, stays an empty item. */
            const scope *holder = &pa.at[level - 1];
            const bool item =
                level < pa.depth && level < pb.depth && pa.at[level].item && pb.at[level].item;
            enter_side left = {SIDE_TEXT, pa.depth, a};
            enter_side right = {SIDE_TEXT, pb.depth, b};
            size_t comment[2];
            if (!apart)
            {
                left.depth = cut_past(&pa, level, false, &left.at);
                side_left(c, &pa, level, false, false, &left);
                /* Text with nothing more on the line after a comment's ends with that comment. */
                const size_t noted_text = blank_start(c, left.at);
                if (left.kind == SIDE_TEXT && noted_text && noted_text < left.at &&
                    litryn_general_comment_at(c, noted_text - 1, comment))
                {
                    left.kind = left.depth > level ? SIDE_ENDS : SIDE_TEXT;
                    left.at = noted_text;
                }
            }
            right.depth = cut_past(&pb, level, true, &right.at);
            side_left(c, &pb, level, true, apart, &right);
            /* Comments alone after the break stay in the heading or the item it splits, what it
             * makes standing after that. */
            const scope *const noted =
                right.kind == SIDE_ENDS && right.depth == level + 1 && level < common
                    ? &pb.at[level]
                    : NULL;
            if (noted && left.depth == level)
            {
                left = (enter_side){SIDE_NONE, level + 1, noted->open_end};
            }
            /* On an empty line below comments the caret is that line's. */
            span below = {right.at, right.at};
            if (right.kind == SIDE_ENDS && !noted)
            {
                litryn_general_notes_alone(c, right.at, pb.at[right.depth - 1].close_start, &below);
            }
            const size_t past = below.start < below.end ? below.end - right.at : 0;
            size_t before = 0;
            planned_edit e = {left.at, right.at, bytes->length, 0};
            if (left.kind == SIDE_LINE)
            {
                r = atom(g, "\\blankline");
            }
            else if (left.kind == SIDE_ENDS && litryn_general_comment_at(c, e.start - 1, comment) &&
                     closer_line(c, &pa.at[left.depth - 1]) == pa.at[left.depth - 1].close_start)
            {
                r = append(bytes, le, le_length); /* The comment's own. */
            }
            if (apart && length)
            {
                r = literal_landing ? append(bytes, text, length)
                                    : append_typed(g, text, length, c->hides && c->hides[0], true,
                                                   landing == SCOPE_ROW);
            }
            const size_t typed = bytes->length - e.offset;
            for (size_t i = left.depth; r == LITRYN_OK && i > level + (noted != NULL); --i)
            {
                r = close_scope(c, &pa.at[i - 1], i == pa.depth ? left_spelled : NULL,
                                i < left.depth || left.kind != SIDE_NONE, bytes);
            }
            /* Comments the selection held stay, at the earlier half's end. */
            const span indent = level_indent(c, &pa, level, a);
            g->comment_start = bytes->length;
            r = r == LITRYN_OK ? kept_comments(c, pa.at[common - 1].body, e.start, e.end, indent,
                                               bytes, le, le_length)
                               : r;
            g->comment_end = bytes->length;
            if (noted)
            {
                e.length = bytes->length - e.offset;
                before = e.length - (e.end - e.start); /* May wrap: a sum of places. */
                edits[count++] = e;
                e = (planned_edit){noted->end, noted->end, bytes->length, 0};
                right.kind = noted->item ? SIDE_NONE : SIDE_LINE;
                right.depth = level + noted->item;
            }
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
            /* The line ending before a comment that a paragraph's rest starts with is the break's
             * second. */
            size_t ending_at = e.end;
            unsigned char next = 0;
            while (byte_at(c, ending_at, &next) && (next == ' ' || next == '\t'))
            {
                ++ending_at;
            }
            const bool ended = !item && right.kind == SIDE_TEXT && right.depth == level &&
                               (next == '\n' || next == '\r') &&
                               litryn_general_comment_at(c, blank_end(c, ending_at), comment);
            e.end = ended ? ending_at : e.end;
            for (int k = apart_as ? 2 : item || ended ? 1 : 0; r == LITRYN_OK && k < 2; ++k)
            {
                r = append(bytes, le, le_length);
            }
            if (r == LITRYN_OK && !item && !ended)
            {
                r = append_source(c, bytes, indent.start, indent.end);
            }
            for (size_t i = level; r == LITRYN_OK && i < right.depth; ++i)
            {
                const bool none =
                    i + 1 == right.depth && (right.kind == SIDE_NONE || right.kind == SIDE_ENDS);
                r = i < common && pb.at[i].single ? heading_header(c, pb.at[i].node, bytes)
                    : i + 1 == pb.depth && right_spelled
                        ? open_scope(c, &pb.at[i], right_spelled, true, bytes)
                    : none ? open_scope(c, &pb.at[i], NULL, false, bytes)
                           : reopen(c, &pb.at[i], b, bytes);
            }
            const size_t rest = bytes->length - e.offset;
            if (r == LITRYN_OK && right.kind == SIDE_LINE)
            {
                r = atom(g, "\\blankline");
                post_kind = apart ? post_kind : LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            }
            else if (r == LITRYN_OK && noted)
            {
                r = append_source(c, bytes, noted->close_start, noted->end);
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            e.length = bytes->length - e.offset;
            edits[count++] = e;
            /* Where the first half ends, after what is typed, or the second begins. */
            caret = e.start + before + (apart ? typed : rest + past);
            post_kind = past && !apart ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START : post_kind;
            affinity =
                apart ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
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
        /* What follows the first byte: the typed text's second, or what follows it. */
        unsigned char second = 0;
        const int beyond = length > 1                     ? text[1]
                           : length == 1                  ? follow
                           : more                         ? -1
                           : byte_at(c, end + 1, &second) ? second
                                                          : -1;
        unsigned char dot = 0;
        if (!literal_landing && litryn_general_bare_command_before(c, start) &&
            litryn_edit_name_needs_end(next, beyond) &&
            !(next == '[' && (beyond == '[' || beyond == '=')) /* shield_openers ends it. */)
        {
            r = append(bytes, LITRYN_EDIT_NAME_END, sizeof(LITRYN_EDIT_NAME_END) - 1);
        }
        else if (!literal_landing && start > 1 && byte_at(c, start - 1, &dot) && dot == '.' &&
                 litryn_general_bare_command_before(c, start - 1) &&
                 ((next | 32) >= 'a' && (next | 32) <= 'z'))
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
            const bool left = c->hides ? c->hides[0]
                                       : start && byte_at(c, start - 1, &before) &&
                                             (before == ' ' || before == '\t');
            const bool right =
                c->hides ? c->hides[1]
                         : !more && byte_at(c, end, &after) && (after == ' ' || after == '\t');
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
                /* Straight after a comment's line the text goes on past the commands ending there.
                 */
                size_t on = e.end;
                size_t comment[2];
                const size_t before = blank_start(c, start);
                for (size_t i = pb.depth;
                     before < start && litryn_general_comment_at(c, before - 1, comment) &&
                     i > b_blocks && pb.at[i - 1].kind == SCOPE_INLINE &&
                     blank_between(c, on, pb.at[i - 1].close_start);
                     --i)
                {
                    on = pb.at[i - 1].end;
                }
                caret = litryn_general_paragraph_right(c, pb.at[pb.depth - 1].close_start, e.end,
                                                       &unused_right)
                            ? text_end(c, caret)
                            : caret + (text_start(c, on) - e.end);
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
        size_t at_offset = bytes->length;
        r = kept_comments(c, pa.at[common - 1].body, start, end, level_indent(c, &pa, common, a),
                          bytes, le, le_length);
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
            const size_t noted = !length && !e.length && (holder->single || holder->caption)
                                     ? litryn_general_noted_line(
                                           c, holder, start, end) /* It takes no `\\blankline`. */
                                     : SIZE_MAX;
            if (noted != SIZE_MAX)
            {
                caret = noted - (noted > start ? end - start : 0);
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post_kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
            }
            else if (!length && e.length == 0 && (common == 1 || holder->line) &&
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
                r = litryn_general_paragraph_end(c, inner->body, b, &joined);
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
            /* Two items of a list become one, which goes on with what the second one keeps. */
            const bool one_item =
                keeping > common && a_blocks > common && pa.at[common].item && pb.at[common].item;
            const size_t kept = common + (one_item ? 1 : 0);
            for (; one_item && keeping == kept && to > joined && byte_at(c, to - 1, &trail) &&
                   (trail == ' ' || trail == '\t');
                 --to)
            {
            }
            /* The joined paragraph left with no text is an empty one: a block that holds nothing
             * more keeps its braces empty. */
            const scope *const holder = &pa.at[a_blocks - 1];
            const bool vacant = !length && !e.length && !keeps && !inner->literal &&
                                !holder->literal && blank_between(c, e.end, joined);
            const bool empty_body =
                vacant && !comments && (a_blocks == 1 || holder->line) &&
                blank_between(c, holder->open_end, e.start) &&
                (a_blocks > kept ||
                 (keeping == common && blank_between(c, to, holder->close_start)));
            size_t unused_left = 0;
            const bool empty_line =
                vacant && !empty_body && paragraph_left(c, holder->open_end, e.start, &unused_left);
            if (empty_body)
            {
                e.start = holder->open_end;
                joined = a_blocks > common ? joined : e.end;
                to = a_blocks > common ? to : holder->close_start;
            }
            if (empty_body || empty_line)
            {
                caret = e.start;
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post_kind = empty_body ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                                       : LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            }
            /* The text the join moves, [e.end, joined), written for the body it comes into: a
             * `\\verbatim`'s as text, text as a `\\verbatim`'s when it is text alone. */
            const scope *into = a_blocks > common ? &pa.at[a_blocks - 1] : NULL;
            const bool into_literal = into && into->literal;
            const size_t moved = e.end < joined ? e.end : joined;
            litryn_vector converted = {0};
            r = litryn_vector_init(&converted, c->allocator, 1, 1);
            bool fits = true;
            if (r == LITRYN_OK && into_literal)
            {
                fits = inner->literal || b_inline == b_blocks;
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
                while (!e.length && line && byte_at(c, line - 1, &x) && (x == ' ' || x == '\t'))
                {
                    --line;
                }
                const bool line_start =
                    !e.length && (!line || (byte_at(c, line - 1, &x) && (x == '\n' || x == '\r')));
                r = listing_to_text(c, inner, moved, joined, left, line_start, &converted);
            }
            fits = fits && !(into_literal && keeps);
            /* A `\\verbatim` left with no text goes, unless it takes what the range leaves. */
            const scope *const first = &pa.at[pa.depth - 1];
            const bool goes =
                !length && first->kind == SCOPE_VERBATIM && blank_between(c, first->open_end, a);
            if (r != LITRYN_OK || !fits || (goes && blank_between(c, moved, joined)))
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
                return plan_edits(c, goes ? first->start : a0, b0, text, length, kind, ending,
                                  !goes, g, planned);
            }
            /* The comments go first: move them past this edit's own bytes. */
            litryn_vector tail = {0};
            r = litryn_vector_init(&tail, c->allocator, 1, 1);
            r = r == LITRYN_OK ? append(&tail, (const unsigned char *)bytes->data + at_offset,
                                        bytes->length - at_offset)
                               : r;
            bytes->length = at_offset;
            r = r == LITRYN_OK && empty_line ? atom(g, "\\blankline") : r;
            e.length = bytes->length - e.offset;
            at_offset = bytes->length;
            for (size_t i = a_blocks; r == LITRYN_OK && i > kept; --i)
            {
                r = close_scope(c, &pa.at[i - 1], i == pa.depth ? left_spelled : NULL,
                                i < a_blocks || !empty_body, bytes);
            }
            /* What follows the joined paragraph in the item it is in stays as it is written. */
            const bool follows = one_item && !comments && a_blocks == kept && b_blocks == kept;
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
            for (int k = 0; r == LITRYN_OK && keeping > common && !follows && k < 2; ++k)
            {
                r = append(bytes, le, le_length);
            }
            for (size_t i = kept; r == LITRYN_OK && i < keeping; ++i)
            {
                r = open_scope(c, &pb.at[i], i + 1 == pb.depth ? right_spelled : NULL, true, bytes);
            }
            planned_edit closing = {joined, follows ? joined : to, at_offset,
                                    bytes->length - at_offset};
            const bool convert = into_literal || inner->literal;
            if (convert && (left_spelled || right_spelled))
            {
                litryn_vector_destroy(&converted);
                return r; /* Its text moves into another body: not planned. */
            }
            if (r == LITRYN_OK && convert)
            {
                /* One edit from the kept start to the closing, the moved text converted in it. */
                const size_t shift = converted.length;
                r = litryn_vector_append(&converted, (const unsigned char *)bytes->data + at_offset,
                                         bytes->length - at_offset);
                bytes->length = at_offset;
                r = r == LITRYN_OK ? append(bytes, converted.data, converted.length) : r;
                /* The atoms written before move with their bytes; a listing's text written as text
                 * holds new ones. */
                move_atoms(g, at_offset, SIZE_MAX, shift);
                r = r == LITRYN_OK && !into_literal ? written(g, at_offset, at_offset + shift) : r;
                g->comment_start += shift;
                g->comment_end += shift;
                e = (planned_edit){e.start, to, e.offset, bytes->length - e.offset};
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
    const litryn_result r = litryn_general_path_of(c, start, &path);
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
                                       litryn_general_edit_kind kind,
                                       const litryn_general_edit_shown *shown,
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
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source),
                               .free = shown ? shown->free : NULL,
                               .hides = shown ? shown->hides : NULL};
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
    *after = *after && litryn_general_paragraph_right(c, holder->close_start, *to, &unused);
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
    litryn_result r = litryn_general_path_of(c, a, &out->pa);
    r = r == LITRYN_OK ? litryn_general_path_of(c, b, &out->pb) : r;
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
        if (s->kind != SCOPE_INLINE || s->note || s->caption)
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
    r = r == LITRYN_OK ? kept_comments(c, pa->at[place->common - 1].body, e.start, e.end,
                                       level_indent(c, pa, level, a), bytes,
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
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path a;
    scope_path b;
    litryn_result r = litryn_general_path_of(&c, start, &a);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, end, &b) : r;
    *literal = r == LITRYN_OK && a.depth && a.depth == b.depth && a.at[a.depth - 1].literal &&
               a.at[a.depth - 1].node == b.at[b.depth - 1].node;
    return r;
}

/* Whether the byte at `at` is one of a literal group's, its delimiters' included. */
static bool in_literal_group(const general_context *c, size_t at)
{
    if (at >= c->length)
    {
        return false;
    }
    const size_t owner =
        litryn_syntax_parent_entry(c->syntax, litryn_blocks_find(&c->syntax->records, 0, at));
    return owner != LITRYN_SYNTAX_NONE &&
           litryn_syntax_record_at(c->syntax, owner)->as.node.kind == LITRYN_SYNTAX_LITERAL;
}

litryn_result litryn_general_edit_prose_group(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              litryn_prose_group *out, bool *found)
{
    if (!source || !syntax || !out || !found || at > litryn_source_length(source) ||
        litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    litryn_syntax_node_info body;
    char name[GENERAL_NAME];
    *found = false;
    if (!in_literal_group(&c, at))
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_general_path_of(&c, at, &path);
    const scope *const s = r == LITRYN_OK && path.depth ? &path.at[path.depth - 1] : NULL;
    *found = s && s->literal && s->kind != SCOPE_LITERAL && s->kind != SCOPE_VERBATIM &&
             s->close_start < s->end;
    if (!*found)
    {
        return r;
    }
    r = node(&c, s->body, &body);
    *out = (litryn_prose_group){.start = body.start, .end = s->end};
    payload_of(&c, s, &out->text, &out->text_end);
    /* What a document's own command makes of its body may stand in a line. */
    const size_t length = litryn_general_command_name(&c, s->node, name);
    out->lines =
        s->kind != SCOPE_INLINE && litryn_command_reserved((const unsigned char *)name, length);
    return r;
}

litryn_result litryn_general_edit_groups_open(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax,
                                              const size_t *places, size_t count,
                                              litryn_vector *edits)
{
    size_t opened = 0; /* Where the last of them ends. */
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_prose_group group;
        bool found;
        r = litryn_general_edit_prose_group(source, revision, syntax, places[i], &group, &found);
        if (r == LITRYN_OK && found && group.end > opened)
        {
            opened = group.end;
            r = litryn_prose_group_open(source, revision, &group, edits);
        }
    }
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
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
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
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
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
        else if (litryn_general_scope_of(c, child, &info, &s) && s.kind == SCOPE_CELL)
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
            name_is(name, litryn_general_command_name(c, s->node, name), holders,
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
        const litryn_result r = litryn_general_path_of(c, *at, &path);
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
    r = r == LITRYN_OK ? litryn_general_path_of(c, a, &pa) : r;
    r = r == LITRYN_OK ? litryn_general_path_of(c, b, &pb) : r;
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
        r = litryn_general_path_of(c, a, &pa);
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
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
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

bool litryn_general_inline_call(const general_context *c, size_t id)
{
    static const char *const calls[] = {"blankline",  "break",    "space",   "newline",
                                        "tab",        "verb",     "ref",     "page-number",
                                        "page-count", "footnote", "endnote", "today"};
    char name[GENERAL_NAME];
    const size_t n = litryn_general_command_name(c, id, name);
    return name_is(name, n, calls, sizeof(calls) / sizeof(*calls)) ||
           name_is(name, n, inline_names, sizeof(inline_names) / sizeof(*inline_names));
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
    const general_context c = {.allocator = g->allocator,
                               .source = g->source,
                               .revision = g->revision,
                               .length = litryn_source_length(g->source)};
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
