#include "edit_general_internal.h"

#include "authored_plan.h"
#include "authored_wrapper.h"
#include "command_names.h"
#include "listing_indent.h"
#include "litryn/authored.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "source_form.h"
#include "syntax_internal.h"

#include <stdlib.h>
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
    /* The kept comments' bytes in `bytes`, written at a line's start by design. */
    size_t comment_start, comment_end;
    size_t begins; /* One past where in `bytes` a line of the source goes on empty; 0 for none. */
    /* size_t: where in `bytes` the name end of each atom the plan writes stands, dropped where
     * nothing would continue the name (end_atoms); retained source is never among them. */
    litryn_vector atoms;
    const char *ending; /* The document's line ending. */
    bool pasted;        /* What goes in is copied source. */
    size_t shed[2][2];  /* Its first and last block's header, where the text joins without it. */
};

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
    const bool wrapper = is_wrapper(info);
    size_t body = wrapper ? id : LITRYN_SYNTAX_NONE;
    scope_kind kind = SCOPE_INLINE;
    bool single = false, caption = false, item = false, flow = false, note = false, title = false;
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
        title = kind == SCOPE_BLOCK &&
                ((n == 5 && !memcmp(name, "title", 5)) || (n == 6 && !memcmp(name, "author", 6)));
        flow = single || title ||
               (kind == SCOPE_BLOCK && n == 5 &&
                (!memcmp(name, "block", 5) || !memcmp(name, "quote", 5)));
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
                   .title = title,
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
static bool margin_scope(const general_context *c, size_t command, size_t at, scope *out)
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
    bool binding = false;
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
            binding = true;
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
            margin_scope(c, child, at, &s))
        {
            path->margin = true;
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
    out->margin = false;
    bool found = false;
    return descend(c, litryn_syntax_tree_root(c->syntax), at, out, &found);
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

/* Whether the body of `s` holds parts, not text: code, where a comment opens anywhere on its line.
 */
static bool holds_parts(const general_context *c, const scope *s)
{
    char name[GENERAL_NAME];
    const size_t length = litryn_general_command_name(c, s->node, name);
    return litryn_command_holds_parts((const unsigned char *)name, length);
}

/* The first comment under `id` that stands whole in [from, to). */
static bool comment_in(const general_context *c, size_t id, size_t from, size_t to,
                       size_t comment[2])
{
    litryn_syntax_node_info info;
    for (size_t child = child_reaching(c, id, from + 1);
         child != LITRYN_SYNTAX_NONE && node(c, child, &info) == LITRYN_OK && info.start < to;
         child = next_sibling(c, child))
    {
        const size_t end = info.start + info.length;
        if (info.kind == LITRYN_SYNTAX_COMMENT && info.start >= from && end <= to)
        {
            comment[0] = info.start;
            comment[1] = end;
            return true;
        }
        if (info.kind != LITRYN_SYNTAX_COMMENT && info.child_count &&
            comment_in(c, child, from, to, comment))
        {
            return true;
        }
    }
    return false;
}

/* The comment that stands behind `at` on its line. */
static bool comment_behind(const general_context *c, size_t at, size_t comment[2])
{
    unsigned char x = 0;
    while (byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    return x == '-' && litryn_general_comment_at(c, at, comment) && comment[0] == at;
}

/* The plan's bytes from `start` on hold comments of the source written again. */
static void notes_held(litryn_general_edit *g, size_t start)
{
    g->comment_start = g->comment_start < g->comment_end ? g->comment_start : start;
    g->comment_end = g->bytes.length;
}

/* Whether the plan's last bytes are a comment's, on whose line nothing more goes. */
static bool ends_noted(const litryn_general_edit *g)
{
    return g->comment_start < g->comment_end && g->comment_end == g->bytes.length;
}

/* The spaces before the comment at `at` where it starts its line in the body of `in`, the inline
 * commands there aside. */
static bool noted_indent(const general_context *c, const scope *in, size_t at, span *out)
{
    scope_path path;
    const size_t line = line_start(c, at);
    unsigned char x = 0;
    size_t depth = litryn_general_path_of(c, at, &path) == LITRYN_OK ? path.depth : 0;
    while (depth && path.at[depth - 1].kind == SCOPE_INLINE)
    {
        --depth;
    }
    if (!depth || path.at[depth - 1].node != in->node || line <= in->open_end ||
        !byte_at(c, line - 1, &x) || (x != '\n' && x != '\r'))
    {
        return false;
    }
    *out = (span){line, at};
    return true;
}

/* Where comments written again stand: each below what is written, on a line of its own, the one
 * behind a place on its line staying there (NOTES_BEHIND); or above what comes next, from the start
 * of a line on, which what comes next has then. */
typedef enum notes_place
{
    NOTES_BELOW,
    NOTES_BEHIND,
    NOTES_ABOVE
} notes_place;

/* Writes the comments of the source [from, to) again in the body of `in`, on lines of their own:
 * one that stands on one there as far in as it does, which the others, *indent, follow. In text
 * each has the blank that makes it a comment. */
static litryn_result write_notes(const general_context *c, litryn_general_edit *g, const scope *in,
                                 size_t from, size_t to, span *indent, notes_place place)
{
    litryn_vector *const bytes = &g->bytes;
    const size_t start = bytes->length;
    const bool text = !holds_parts(c, in);
    size_t comment[2];
    litryn_result r = LITRYN_OK;
    if (place == NOTES_BEHIND && comment_behind(c, from, comment) && comment[1] <= to)
    {
        r = append_source(c, bytes, from, comment[1]);
        from = comment[1];
    }
    for (; r == LITRYN_OK && from < to && comment_in(c, 0, from, to, comment); from = comment[1])
    {
        const bool begins = g->begins == bytes->length + 1; /* Its line: none is ended for it. */
        unsigned char x = ' ';
        const size_t opened = comment[0] + 2;
        const bool tight =
            text && opened < comment[1] && byte_at(c, opened, &x) && x != ' ' && x != '\t';
        (void)noted_indent(c, in, comment[0], indent);
        for (int part = 0; r == LITRYN_OK && part < 2; ++part)
        {
            if ((place == NOTES_ABOVE) != !part)
            {
                r = begins ? LITRYN_OK : append(bytes, g->ending, strlen(g->ending));
                r = r == LITRYN_OK && !begins ? append_source(c, bytes, indent->start, indent->end)
                                              : r;
                continue;
            }
            r = tight ? append(bytes, "-- ", 3) : r;
            r = r == LITRYN_OK ? append_source(c, bytes, tight ? opened : comment[0], comment[1])
                               : r;
        }
    }
    if (bytes->length > start)
    {
        notes_held(g, start);
    }
    return r;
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

/* The text [from, to) of the `\\verbatim` `owner` written as text shows it, its lines' shared
 * indentation left out: escaped as typing writes it, a line ending `\\newline`, a tab `\\tab`
 * (each ended by `()` where what follows needs it), two hyphens starting a line `\\--`. `left`: a
 * space stands before it; `line_start`: it starts a source line. */
static litryn_result listing_to_text(const general_context *c, const scope *owner, size_t from,
                                     size_t to, bool left, bool line_start, litryn_vector *out)
{
    size_t payload = 0;
    size_t payload_end = 0;
    size_t line = from;
    payload_of(c, owner, &payload, &payload_end);
    unsigned char x = 0;
    size_t first = 0;
    size_t indent = 0;
    litryn_result r =
        litryn_listing_indent(c->source, payload, payload_end - payload, &first, &indent);
    while (line > payload && byte_at(c, line - 1, &x) && x != '\n' && x != '\r')
    {
        --line;
    }
    const size_t end = to < payload_end ? to : payload_end;
    litryn_vector text = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&text, c->allocator, 1, 1) : r;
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

/* Whether a line ends at `at`, past its spaces. */
static bool line_ends(const general_context *c, size_t at)
{
    unsigned char x = 0;
    while (byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    return x == '\n' || x == '\r';
}

litryn_result litryn_general_reopen_scope(const general_context *c, const scope *s, size_t at,
                                          litryn_vector *out)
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

/* Where the line ending before `line` starts; `line` where none stands there. */
static size_t ending_start(const general_context *c, size_t line)
{
    unsigned char x = 0;
    if (!line || !byte_at(c, line - 1, &x) || (x != '\n' && x != '\r'))
    {
        return line;
    }
    const bool feed = x == '\n';
    --line;
    return line - (feed && line && byte_at(c, line - 1, &x) && x == '\r');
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
    left = ending_start(c, left);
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
 * for none. The comments the plan writes again are passed. */
static litryn_result opener_made(const general_context *c, const litryn_general_edit *g,
                                 litryn_vector *plan, size_t i, size_t *within, size_t *at)
{
    litryn_authored_plan_edit *const e = (litryn_authored_plan_edit *)plan->data + i;
    const litryn_authored_plan_edit whole = *e;
    const unsigned char *const insert = whole.insert;
    const size_t offset = ((const size_t *)g->offsets.data)[i];
    litryn_authored_edit_measurement work = {0};
    bool found = false;
    bool shieldable = false;
    bool comment = false;
    size_t before = 0;
    size_t after = 0;
    size_t passed = 0; /* The insert is asked about from here on, a line ending. */
    *within = *at = SIZE_MAX;
    litryn_result r = LITRYN_OK;
    do
    {
        *e = (litryn_authored_plan_edit){.start = whole.start,
                                         .delete_length = whole.delete_length,
                                         .insert = insert + passed,
                                         .insert_length = whole.insert_length - passed};
        r = litryn_edit_comment_opener(c->source, c->syntax, plan->data, plan->length, i, &found,
                                       &shieldable, &before, &after, &work);
        after += passed;
        comment = r == LITRYN_OK && found && shieldable && !before && after < whole.insert_length &&
                  offset + after >= g->comment_start && offset + after < g->comment_end;
        for (passed = after; comment && passed < whole.insert_length && insert[passed] != '\n' &&
                             insert[passed] != '\r';
             ++passed)
        {
        }
    } while (comment && passed < whole.insert_length);
    *e = whole;
    if (r != LITRYN_OK || !found || !shieldable || comment)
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
        *within = !g->pasted && prose_at(c, e->start) ? after : *within;
    }
    else
    {
        const size_t start = e->start + e->delete_length + (after - e->insert_length);
        const bool kept = i + 1 == plan->length || start < e[1].start;
        *at = kept && prose_at(c, start) ? start : *at;
    }
    return r;
}

/* `text` of the plan's own at the place `at` of the source, as an edit there. *place is where it
 * stands in the document the edits make. */
static litryn_result written_there(litryn_general_edit *g, size_t at, const char *text,
                                   size_t *place)
{
    const size_t offset = g->bytes.length;
    const litryn_source_edit own = {.start = at, .insert_length = strlen(text)};
    litryn_result r = append(&g->bytes, text, strlen(text));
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

/* The same at `within` in what g->edits[i] inserts. */
static litryn_result written_within(litryn_general_edit *g, size_t i, size_t within,
                                    const char *text, size_t *place)
{
    const size_t length = strlen(text);
    const litryn_result r = append(&g->bytes, text, length);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_edit *const e = g->edits.data;
    size_t *const offsets = g->offsets.data;
    unsigned char *const bytes = g->bytes.data;
    const size_t q = offsets[i] + within;
    memmove(bytes + q + length, bytes + q, g->bytes.length - length - q);
    memcpy(bytes + q, text, length);
    *place = e[i].start + within;
    for (size_t j = 0; j < g->edits.length; ++j)
    {
        *place += j < i ? e[j].insert_length - e[j].delete_length : 0;
        offsets[j] += j != i && offsets[j] >= q ? length : 0;
    }
    e[i].insert_length += length;
    g->comment_start += g->comment_start >= q && g->comment_start < g->comment_end ? length : 0;
    g->comment_end += g->comment_end > q ? length : 0;
    return r;
}

/* Ends each command name of the source that an edit brings before what would go on with it
 * (litryn_edit_name_needs_end), before the dot of the qualified name it would make too. Its own
 * body or options, and brackets, which shield_openers keeps text, need no end. *caret, in the
 * document the edits make, stays after it. */
static litryn_result end_names(const general_context *c, litryn_general_edit *g, size_t *caret)
{
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < g->edits.length; ++i)
    {
        litryn_source_edit *const e = (litryn_source_edit *)g->edits.data + i;
        const size_t offset = ((const size_t *)g->offsets.data)[i];
        const int next = planned_byte(c, g, i, offset);
        const int beyond = planned_byte(c, g, i, offset + 1);
        const bool brackets = beyond == '[' || beyond == '=';
        unsigned char own[2] = {0};
        unsigned char dot = 0;
        (void)(byte_at(c, e->start, &own[0]) && byte_at(c, e->start + 1, &own[1]));
        const bool alone = e->start && (!i || e[-1].start + e[-1].delete_length < e->start);
        const bool dotted = alone && e->start > 1 && byte_at(c, e->start - 1, &dot) && dot == '.' &&
                            (next | 32) >= 'a' && (next | 32) <= 'z' &&
                            litryn_general_bare_command_before(c, e->start - 1);
        const bool named = alone && own[0] != '{' && own[0] != '(' &&
                           !(own[0] == '[' && (own[1] == '[' || own[1] == '=')) &&
                           litryn_edit_name_needs_end(next, beyond) && !(next == '[' && brackets) &&
                           litryn_general_bare_command_before(c, e->start);
        if ((!named && !dotted) || !prose_at(c, e->start - 1))
        {
            continue;
        }
        size_t place;
        e->start -= dotted;
        e->delete_length += dotted;
        r = written_within(g, i, 0, dotted ? LITRYN_EDIT_NAME_END "." : LITRYN_EDIT_NAME_END,
                           &place);
        const size_t grown = sizeof(LITRYN_EDIT_NAME_END) - 1;
        *caret += *caret >= place + dotted ? grown : 0;
    }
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
            r = written_there(g, at, "\\", &place);
        }
        else if (r == LITRYN_OK && within != SIZE_MAX)
        {
            r = written_within(g, i, within, "\\", &place);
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

/* Whether the plan leaves each `--` what it is, a comment's opener or text (FRONTEND "Comments and
 * Lua"): the comments it writes again start their lines and are not asked for. */
static litryn_result comments_stay(const general_context *c, const litryn_general_edit *g,
                                   bool *out)
{
    litryn_vector masked;
    litryn_vector edits = {0};
    litryn_result r = litryn_vector_init(&masked, c->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&edits, c->allocator, sizeof(litryn_source_edit),
                                            _Alignof(litryn_source_edit))
                       : r;
    r = r == LITRYN_OK ? append(&masked, g->bytes.data, g->bytes.length) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&edits, g->edits.data, g->edits.length) : r;
    if (r == LITRYN_OK)
    {
        unsigned char *const bytes = masked.data;
        for (size_t i = g->comment_start; i < g->comment_end; ++i)
        {
            bytes[i] = bytes[i] == '-' ? 'x' : bytes[i];
        }
        litryn_source_edit *const all = edits.data;
        const size_t *const offsets = g->offsets.data;
        for (size_t i = 0; i < edits.length; ++i)
        {
            all[i].insert = all[i].insert_length ? bytes + offsets[i] : NULL;
        }
        bool hazard = false;
        r = litryn_source_comment_prefix_hazard(c->source, c->revision, all, edits.length, &hazard);
        *out = r == LITRYN_OK && !hazard;
    }
    litryn_vector_destroy(&masked);
    litryn_vector_destroy(&edits);
    return r;
}

/* The plan's edits, in order, and the caret after them. */
static litryn_result commit_plan(const general_context *c, const planned_edit *edits, size_t count,
                                 size_t caret, litryn_authored_edit_affinity affinity,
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
    r = end_names(c, g, &caret);
    r = r == LITRYN_OK ? shield_openers(c, g, &caret) : r;
    r = r == LITRYN_OK ? comments_stay(c, g, planned) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_edit *const all = g->edits.data;
    const size_t *const offsets = g->offsets.data;
    for (size_t i = 0; i < g->edits.length; ++i)
    {
        all[i].insert =
            all[i].insert_length ? (const unsigned char *)g->bytes.data + offsets[i] : NULL;
    }
    g->post = (litryn_authored_edit_post_selection){.source_id = {11103},
                                                    .revision = c->revision + 1,
                                                    .start = caret,
                                                    .length = 0,
                                                    .start_affinity = affinity,
                                                    .end_affinity = affinity,
                                                    .kind = post_kind};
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
    size_t below = SIZE_MAX; /* The line below the comments that cell keeps, where the caret is. */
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
            size_t from = cell.open_end;
            for (size_t k = 0; !bare && k <= last + 1; ++k)
            {
                span notes;
                const size_t to = k <= last ? all[k].start : cell.close_start;
                if (litryn_general_notes_alone(c, from, to, &notes) && notes.start < notes.end)
                {
                    below = notes.end;
                }
                from = k <= last ? all[k].end : to;
            }
        }
    }
    *caret = below != SIZE_MAX ? below : *caret;
    const planned_edit *const edits = plan->data;
    for (size_t i = 0; below != SIZE_MAX && i < plan->length; ++i)
    {
        *caret -= edits[i].end <= below ? edits[i].end - edits[i].start - edits[i].length : 0;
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
            c, plan.data, plan.length, caret,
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

/* Where the line of `s`'s closer starts, its line ending with it, or the closer where text stands
 * on its line: a body written on lines of its own closes on one. */
static size_t closer_line(const general_context *c, const scope *s)
{
    const size_t line = line_start(c, s->close_start);
    const size_t ending = line > s->open_end ? ending_start(c, line) : line;
    const bool own = (s->kind == SCOPE_BLOCK || s->kind == SCOPE_VERBATIM) && ending < line;
    return own ? ending : s->close_start;
}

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
    const scope *round = NULL; /* What the first table stands in, but for what holds both ends. */
    for (size_t k = ta; in_a && k >= common && (k == ta || from == limit); --k)
    {
        round = k == common ? NULL : &pa->at[k - 1];
        limit = round ? round->close_start : b;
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
    size_t caret = a;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_edit_post_kind post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    litryn_result r = LITRYN_OK;
    if (from < to || (!in_a && (length || split)))
    {
        /* What stands after a table has no paragraph to join: it keeps its own blocks, and what
         * ends the first table's own stays as it is where no more goes. */
        const bool within = round && round->end <= next && noted_end(c, round->end, next) == next;
        r = in_a ? plan_edits(c, past, within ? closer_line(c, round) : next, NULL, 0,
                              LITRYN_GENERAL_EDIT_REPLACE, ending, !within, g, planned)
                 : plan_edits(c, from, to, text, length, kind, ending, false, g, planned);
        if (r != LITRYN_OK || !*planned || !g->edits.length)
        {
            return r;
        }
        *planned = false;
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
        r = commit_plan(c, plan.data, plan.length, caret, affinity, post_kind, g, planned);
    }
    litryn_vector_destroy(&plan);
    litryn_vector_destroy(&spans);
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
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

/* Where the closer of `s` is copied from behind what it keeps up to `kept`, `next` where it stands
 * right behind that: with its line, but behind text that is all on its opener's, or that ends with
 * a line ending and is no listing's, without. */
static size_t closer_from(const general_context *c, const scope *s, size_t kept, bool next)
{
    unsigned char x = 0;
    while (kept > s->open_end && byte_at(c, kept - 1, &x) && (x == ' ' || x == '\t'))
    {
        --kept;
    }
    bool line = kept > s->open_end && byte_at(c, kept - 1, &x) && (x == '\n' || x == '\r');
    const bool ended = line && next && s->kind != SCOPE_VERBATIM;
    for (size_t at = s->open_end; !line && at < kept && byte_at(c, at, &x); ++at)
    {
        line = x == '\n' || x == '\r';
    }
    return line && !ended ? closer_line(c, s) : s->close_start;
}

litryn_result litryn_general_close_scope(const general_context *c, const scope *s,
                                         const respelling *spelled, size_t kept, bool next,
                                         litryn_vector *out)
{
    if (spelled)
    {
        return literal_delimiter(out, ']', spelled->level);
    }
    const size_t from = closer_from(c, s, kept, next);
    const size_t line = line_start(c, kept);
    const bool empty = next && s->kind == SCOPE_VERBATIM && from == s->close_start;
    const litryn_result r = empty && line > s->open_end
                                ? append_source(c, out, ending_start(c, line), line)
                                : LITRYN_OK;
    return r == LITRYN_OK ? append_source(c, out, from, s->end) : r;
}

litryn_result litryn_general_open_scope(const general_context *c, const scope *s,
                                        const respelling *spelled, bool line, litryn_vector *out)
{
    const size_t end = spelled ? spelled->open : line ? opener_line(c, s) : s->open_end;
    const litryn_result r = append_source(c, out, s->start, end);
    return r == LITRYN_OK && spelled ? literal_delimiter(out, '[', spelled->level) : r;
}

/* The scope `s` closed, as litryn_general_close_scope says, or behind a comment on a line of its
 * own, as far in as its opener's, `outer`, where it has none. */
static litryn_result close_noted(const general_context *c, litryn_general_edit *g, const scope *s,
                                 span outer, size_t kept, bool next)
{
    if (!ends_noted(g))
    {
        return litryn_general_close_scope(c, s, NULL, kept, next, &g->bytes);
    }
    const size_t line = closer_line(c, s);
    litryn_result r = LITRYN_OK;
    if (line == s->close_start)
    {
        r = append(&g->bytes, g->ending, strlen(g->ending));
        r = r == LITRYN_OK ? append_source(c, &g->bytes, outer.start, outer.end) : r;
    }
    return r == LITRYN_OK ? append_source(c, &g->bytes, line, s->end) : r;
}

/* Whether a block takes comments below its text: one that closes on a line of its own. */
static bool takes_notes(const general_context *c, const scope *s)
{
    return !s->literal && closer_line(c, s) < s->close_start;
}

/* The blocks of `path` from `depth` down to `level` closed after what they keep up to `kept`, the
 * innermost, `next`, right behind that. The comments of what goes, [*from, to), stay in the block
 * they stand in, one behind another on its line; the innermost's stand below it where it is left
 * `empty` or takes none. *from is past those written. */
static litryn_result close_blocks(const general_context *c, litryn_general_edit *g,
                                  const scope_path *path, size_t depth, size_t level, size_t kept,
                                  bool next, bool empty, size_t *from, size_t to)
{
    const size_t start = *from;
    litryn_result r = LITRYN_OK;
    for (size_t i = depth; r == LITRYN_OK && i > level; --i)
    {
        const scope *const s = &path->at[i - 1];
        const bool first = i == depth;
        const bool takes = !first || (!empty && takes_notes(c, s));
        const size_t end = s->close_start < to ? s->close_start : to;
        span indent = litryn_general_level_indent(c, path, i, kept);
        size_t comment[2];
        r = takes ? write_notes(c, g, s, *from, end, &indent,
                                !first && *from != start ? NOTES_BEHIND : NOTES_BELOW)
                  : r;
        r = r == LITRYN_OK
                ? close_noted(c, g, s, litryn_general_level_indent(c, path, i - 1, s->start),
                              first && empty ? s->open_end : kept, next && first)
                : r;
        *from = !takes && comment_in(c, 0, *from, end, comment) ? *from : s->end;
    }
    return r;
}

/* The scope `s` opened again with the comments it holds before `to`, what it keeps on a line of its
 * own behind them, which starts with the spaces `indent`: *held, or nothing where it holds none. */
static litryn_result open_noted(const general_context *c, litryn_general_edit *g, const scope *s,
                                size_t to, span indent, bool *held)
{
    size_t comment[2];
    *held = comment_in(c, 0, s->open_end, to, comment);
    if (!*held)
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_general_open_scope(c, s, NULL, false, &g->bytes);
    r = r == LITRYN_OK ? write_notes(c, g, s, s->open_end, to, &indent, NOTES_BEHIND) : r;
    r = r == LITRYN_OK ? append(&g->bytes, g->ending, strlen(g->ending)) : r;
    return r == LITRYN_OK ? append_source(c, &g->bytes, indent.start, indent.end) : r;
}

litryn_result litryn_general_kept_spelling(const general_context *c, const scope_path *path,
                                           size_t common, size_t from, size_t to,
                                           const unsigned char *typed, size_t length,
                                           respelling *spelled, const respelling **out)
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

/* Enter (EDITING "Enter") ------------------------------------------------------------------ */

/* What the break leaves of the paragraph on one side of it. */
typedef enum half_kind
{
    HALF_TEXT,   /* Its text, and the scopes round it. */
    HALF_MARKER, /* Nothing that shows: an empty paragraph is written. */
    HALF_EMPTY,  /* Nothing, in a scope that stays, its body empty. */
    HALF_NOTES   /* Nothing, in a scope the comments beside it stay in, or, before the break, an
                    item, which ends with the paragraph before. */
} half_kind;

typedef struct break_half
{
    half_kind kind;
    bool bare;  /* Nothing of its paragraph shows there. */
    bool held;  /* Something stands there that shows nothing: a space, a line break, a format. */
    bool stays; /* A space, a line break or an object that takes no room does. */
    size_t at, depth; /* Where what it keeps ends, or begins, so many scopes deep. */
} break_half;

/* A break as it is planned: the scopes round the two ends of what goes, the first `common` of which
 * hold both, how their literal text is spelled, and, once planned, the edits and their caret. */
typedef struct paragraph_break
{
    const general_context *c;
    litryn_general_edit *g;
    const scope_path *paths[2];
    size_t common;
    const respelling *spelled[2];
    size_t level;     /* The scopes that stay open over the break. */
    bool marker;      /* The caret is an empty paragraph's written out: what follows it is apart. */
    bool spaced;      /* The first half ends with a space, a line ending's. */
    bool lined;       /* A line ending that is a space of the text stays with the break's two. */
    bool undone;      /* A list taken back by its command: a body left empty keeps its lines. */
    span ending_past; /* The one after the objects the second half begins with, which goes. */
    planned_edit edits[4];
    size_t count, caret;
    litryn_authored_edit_affinity affinity;
    litryn_authored_edit_post_kind kind;
    bool *planned; /* Of a plan that needs more edits, and is made by itself. */
} paragraph_break;

static bool marker_at(const general_context *c, size_t id, const litryn_syntax_node_info *info)
{
    static const char *const marker[] = {"blankline"};
    char name[GENERAL_NAME];
    return info->kind == LITRYN_SYNTAX_CONSTRUCT &&
           name_is(name, litryn_general_command_name(c, id, name), marker, 1);
}

/* Whether [from, to) of the part `id` of a paragraph shows nothing at the paragraph's edge: blanks,
 * a comment, a call that takes no room there or an inline command holding no more. In a heading, a
 * caption or an item, `unit`, no `\\space` or line break does either: text of these alone makes
 * none. */
static bool part_bare(const general_context *c, size_t id, const litryn_syntax_node_info *info,
                      size_t from, size_t to, bool unit)
{
    static const char *const plain[] = {"space"};
    char name[GENERAL_NAME];
    scope held;
    switch (info->kind)
    {
        case LITRYN_SYNTAX_TRIVIA:
        case LITRYN_SYNTAX_SOFT_NEWLINE:
        case LITRYN_SYNTAX_COMMENT:
            return true;
        case LITRYN_SYNTAX_NEWLINE:
            return unit;
        case LITRYN_SYNTAX_SPACE:
            return unit && info->length < sizeof("\\space" LITRYN_EDIT_NAME_END) &&
                   name_is(name, litryn_general_command_name(c, id, name), plain, 1);
        case LITRYN_SYNTAX_RAW_CONTENT:
            return blank_between(c, from, to);
        default:
            break;
    }
    if (litryn_general_call_stand(c, id, info) == CALL_BESIDE)
    {
        return true;
    }
    bool bare =
        litryn_general_scope_of(c, id, info, &held) && held.kind == SCOPE_INLINE && !held.literal;
    for (size_t child = bare ? first_child(c, held.body) : LITRYN_SYNTAX_NONE;
         bare && child != LITRYN_SYNTAX_NONE; child = next_sibling(c, child))
    {
        litryn_syntax_node_info part;
        bare = node(c, child, &part) == LITRYN_OK &&
               (part.kind == LITRYN_SYNTAX_TOKEN ||
                part_bare(c, child, &part, part.start, part.start + part.length, unit));
    }
    return bare;
}

/* What stands from the place h->at of `path` to its paragraph's edge, after it or before it:
 * whether nothing of that shows (h->bare). Then the place is the edge: out of the inline commands
 * round it and past what stands there, but for blanks and comments, and calls that take no room
 * before it. */
static void half_read(const general_context *c, const scope_path *path, bool after, break_half *h)
{
    size_t place = h->at;
    size_t own = h->depth;
    while (own > 1 &&
           (path->at[own - 1].kind == SCOPE_INLINE || path->at[own - 1].kind == SCOPE_LITERAL))
    {
        --own;
    }
    const bool unit =
        path->at[own - 1].single || path->at[own - 1].caption || path->at[own - 1].item;
    for (size_t depth = h->depth; depth > 0; --depth)
    {
        const scope *const s = &path->at[depth - 1];
        bool closes = true;
        if (s->literal)
        {
            size_t from = 0;
            size_t to = 0;
            payload_of(c, s, &from, &to);
            const bool code = s->kind != SCOPE_LITERAL;
            if (after ? (code ? !blank_between(c, place, to) : place < to)
                      : (code ? !blank_between(c, from, place) : place > from))
            {
                return;
            }
        }
        else
        {
            size_t edge = place;
            bool passes = true;
            part_walk w = litryn_general_part_beside(c, s->body, place, after);
            for (; w.id != LITRYN_SYNTAX_NONE; litryn_general_part_next(c, &w))
            {
                const litryn_syntax_node_info info = w.info;
                if (litryn_general_paragraph_stop(c, w.id, &info))
                {
                    closes = info.kind == LITRYN_SYNTAX_TOKEN || info.kind == LITRYN_SYNTAX_MISSING;
                    break;
                }
                const size_t end = info.start + info.length;
                if (!part_bare(c, w.id, &info, after && info.start < place ? place : info.start,
                               !after && end > place ? place : end, unit))
                {
                    return;
                }
                const bool blank_part =
                    info.kind == LITRYN_SYNTAX_TRIVIA || info.kind == LITRYN_SYNTAX_SOFT_NEWLINE ||
                    info.kind == LITRYN_SYNTAX_COMMENT || info.kind == LITRYN_SYNTAX_RAW_CONTENT;
                const bool no_room = litryn_general_call_stand(c, w.id, &info) == CALL_BESIDE;
                scope held;
                h->held = h->held || !(blank_part || no_room);
                h->stays = h->stays ||
                           !(blank_part || (litryn_general_scope_of(c, w.id, &info, &held) &&
                                            blank_between(c, held.open_end, held.close_start)));
                passes = passes && (after || !no_room);
                edge = blank_part || !passes ? edge : after ? end : info.start;
            }
            place = edge;
        }
        if ((s->kind != SCOPE_INLINE && s->kind != SCOPE_LITERAL) || !closes)
        {
            h->bare = true;
            h->at = place;
            h->depth = depth;
            return;
        }
        h->held = true;
        place = after ? s->end : s->start;
    }
}

/* What the text of a bare half ends at in the scopes of `path`, `after` its place or before. */
static part_walk half_stop(const general_context *c, const scope_path *path, const break_half *h,
                           bool after)
{
    part_walk w = litryn_general_part_beside(c, path->at[h->depth - 1].body, h->at, after);
    while (w.id != LITRYN_SYNTAX_NONE && !litryn_general_paragraph_stop(c, w.id, &w.info))
    {
        litryn_general_part_next(c, &w);
    }
    return w;
}

/* Whether a deletion of [a, b), its ends in the scopes `pa` and `pb`, leaves nothing that shows of
 * the paragraph their texts join in: it is empty then, whatever stands there that takes no room.
 * Not where a paragraph's break, a blank line or the line ending before a block, is the first or
 * the last thing deleted, with which the paragraph goes too. Nor in a heading or a caption, whose
 * empty paragraph is written nowhere. */
static bool empties_paragraph(const general_context *c, const scope_path *pa, const scope_path *pb,
                              size_t a, size_t b)
{
    /* What stays before `a` and after `b`, and what goes from there. */
    break_half h[4] = {{.at = a, .depth = pa->depth},
                       {.at = b, .depth = pb->depth},
                       {.at = a, .depth = pa->depth},
                       {.at = b, .depth = pb->depth}};
    if (!pa->depth || !pb->depth)
    {
        return false;
    }
    half_read(c, pa, false, &h[0]);
    half_read(c, pb, true, &h[1]);
    half_read(c, pa, true, &h[2]);
    half_read(c, pb, false, &h[3]);
    bool starts = !c->from_before;
    bool ends = true;
    if (h[2].bare)
    {
        const part_walk w = half_stop(c, pa, &h[2], true);
        starts = starts && (w.id == LITRYN_SYNTAX_NONE || w.info.kind != LITRYN_SYNTAX_BLANK_LINE);
    }
    if (h[3].bare)
    {
        const part_walk w = half_stop(c, pb, &h[3], false);
        ends = w.id != LITRYN_SYNTAX_NONE && w.info.kind != LITRYN_SYNTAX_BLANK_LINE &&
               w.info.start >= a;
    }
    const size_t line = line_start(c, b);
    if (h[1].bare && line > a && ending_start(c, line) < line)
    {
        const part_walk w = half_stop(c, pb, &h[1], true);
        ends = ends && (w.id == LITRYN_SYNTAX_NONE || w.info.kind != LITRYN_SYNTAX_CONSTRUCT ||
                        !blank_between(c, b, w.info.start));
    }
    const scope *const holder = &pa->at[(h[0].bare ? h[0].depth : pa->depth) - 1];
    return starts && ends && h[0].bare && h[1].bare && !h[0].held && !h[1].held &&
           !holder->single && !holder->caption;
}

/* Whether the body of `s` holds nothing outside [start, end) but blanks, comments and objects
 * standing free, one of these at least: a story's caret stands behind them. ends[0] is the end of
 * the last one before `start`, else the body's start, ends[1] that of the last of all. */
static bool free_alone(const general_context *c, const scope *s, size_t start, size_t end,
                       size_t ends[2])
{
    bool any = false;
    ends[0] = ends[1] = s->open_end;
    for (part_walk w = litryn_general_part_beside(c, s->body, s->open_end, true);
         w.id != LITRYN_SYNTAX_NONE; litryn_general_part_next(c, &w))
    {
        const bool closes = w.info.start >= s->close_start;
        const bool gone = w.info.start >= start && w.info.start + w.info.length <= end;
        const bool blank_part = w.info.kind == LITRYN_SYNTAX_BLANK_LINE ||
                                w.info.kind == LITRYN_SYNTAX_COMMENT ||
                                blank_between(c, w.info.start, w.info.start + w.info.length);
        if (closes)
        {
            break;
        }
        if (!gone && !blank_part && !litryn_general_stands_free(c, w.id, &w.info))
        {
            return false;
        }
        if (!gone && !blank_part)
        {
            any = true;
            ends[1] = w.info.start + w.info.length;
            ends[0] = w.info.start < start ? ends[1] : ends[0];
        }
    }
    return any;
}

/* Past the call starting at `at` that takes no room in its line or, with `into`, the opening of an
 * inline command whose text starts there; `at` where neither does. */
static size_t past_unshown(const general_context *c, size_t at, bool into)
{
    litryn_syntax_node_info info;
    for (size_t id = child_reaching(c, 0, at + 1);
         id != LITRYN_SYNTAX_NONE && node(c, id, &info) == LITRYN_OK && info.start <= at;
         id = child_reaching(c, id, at + 1))
    {
        scope s;
        if (info.start == at && litryn_general_call_stand(c, id, &info) == CALL_BESIDE)
        {
            return at + info.length;
        }
        if (info.start == at && into && litryn_general_scope_of(c, id, &info, &s) &&
            s.kind == SCOPE_INLINE && !blank_between(c, s.open_end, s.close_start))
        {
            return s.open_end;
        }
    }
    return at;
}

/* The first object in [at, to) that takes no room in its line, `to` where there is none; it ends at
 * *past. */
static size_t object_from(const general_context *c, size_t at, size_t to, size_t *past)
{
    size_t comment[2];
    *past = to;
    while (at < to)
    {
        const bool noted = litryn_general_comment_at(c, at, comment);
        const size_t end = noted ? comment[1] : past_unshown(c, at, false);
        if (!noted && end > at)
        {
            *past = end;
            return at;
        }
        at = noted ? end : at + 1;
    }
    return to;
}

/* The objects in `in` that take no room in their lines, one after another. */
static litryn_result objects_kept(const general_context *c, span in, litryn_vector *out)
{
    litryn_result r = LITRYN_OK;
    size_t past = in.end;
    for (size_t at = object_from(c, in.start, in.end, &past); r == LITRYN_OK && at < in.end;
         at = object_from(c, past, in.end, &past))
    {
        r = append_source(c, out, at, past);
    }
    return r;
}

/* Before the blanks that end at `at`, but for those that end a comment. */
static size_t noted_text(const general_context *c, size_t at)
{
    const size_t end = blank_start(c, at);
    size_t comment[2] = {end, end};
    return end && litryn_general_comment_at(c, end - 1, comment) ? comment[1] : end;
}

/* What is left of a half that shows nothing: the scopes from `level` in that hold nothing more
 * there go with its text, but for a caption, an item of a list that keeps others or stands below
 * its item's text and, with `stays`, a paragraph's own block. */
static void half_left(const general_context *c, const scope_path *path, size_t level, bool after,
                      bool stays, break_half *h)
{
    size_t at = h->at;
    size_t depth = h->depth;
    for (; depth > level; --depth)
    {
        const scope *const s = &path->at[depth - 1];
        if (!(after ? blank_between(c, at, s->close_start) : blank_between(c, s->open_end, at)))
        {
            break;
        }
        const scope *const list = s->item && depth - 1 > level ? &path->at[depth - 2] : NULL;
        const bool below = list && !after && depth > 2 && list[-1].item &&
                           !blank_between(c, list[-1].open_end, list->start);
        if ((stays && (s->flow || s->item)) || (s->caption && !after) ||
            (s->item && (!list || below ||
                         !(after ? blank_between(c, s->end, list->close_start)
                                 : blank_between(c, list->open_end, s->start)))))
        {
            h->kind = HALF_EMPTY;
            h->at = after ? s->close_start : s->open_end;
            h->depth = depth;
            return;
        }
        at = after ? s->end : s->start;
    }
    const scope *const s = &path->at[depth - 1];
    const bool notes =
        depth > level && (after     ? noted_end(c, at, s->close_start) == s->close_start
                          : s->item ? !free_within(c, s->open_end, at) ||
                                          !blank_between(c, s->open_end, before_free(c, at))
                                    : noted_start(c, at, s->open_end) == s->open_end);
    h->kind = notes ? HALF_NOTES : HALF_MARKER;
    h->at = notes && !after ? noted_text(c, at) : at;
    h->depth = depth;
}

/* A line ending of the document's, `count` of them. */
static litryn_result lines(const paragraph_break *k, size_t count)
{
    litryn_result r = LITRYN_OK;
    for (; r == LITRYN_OK && count; --count)
    {
        r = append(&k->g->bytes, k->g->ending, strlen(k->g->ending));
    }
    return r;
}

/* A blank line, and the spaces the next one starts with. */
static litryn_result parted(const paragraph_break *k, span indent)
{
    const litryn_result r = lines(k, 2);
    return r == LITRYN_OK ? append_source(k->c, &k->g->bytes, indent.start, indent.end) : r;
}

/* Whether something stands on the line of `at` beside it, in the body of `s`. */
static bool on_line(const general_context *c, const scope *s, size_t at, bool after)
{
    unsigned char x = '\n';
    while (after ? at < s->close_start : at > s->open_end)
    {
        if (!byte_at(c, after ? at : at - 1, &x) || (x != ' ' && x != '\t'))
        {
            break;
        }
        at = after ? at + 1 : at - 1;
        x = '\n';
    }
    return x != '\n' && x != '\r';
}

/* Whether `id` is a block a paragraph may hold among its lines. */
static bool within_paragraph(const general_context *c, size_t id,
                             const litryn_syntax_node_info *info)
{
    return litryn_general_call_stand(c, id, info) == CALL_APART &&
           litryn_general_among_lines(c, id);
}

/* The line endings missing between what is written at `at` in the body of `s`, an empty paragraph's
 * marker or `words`, and what stands `after` it there, or before it: a blank line parts text from
 * it, and `words` from the blocks a paragraph goes on past, one line ending anything else. Words go
 * on with the text past the comments and the objects that take no room beside them, unless a blank
 * line stands there. *line whether some stand right beside it. */
static size_t line_missing(const general_context *c, const scope *s, size_t at, bool after,
                           bool words, bool *line)
{
    const size_t edge = after ? s->close_start : s->open_end;
    size_t beside = 0;
    size_t needs = 0;
    bool parted = false;
    for (bool past = false;; past = true)
    {
        size_t stands = 0;
        unsigned char last = 0;
        for (unsigned char x = 0; at != edge && byte_at(c, after ? at : at - 1, &x) && blank(x);
             last = x)
        {
            const bool pair = after ? last == '\r' && x == '\n' : last == '\n' && x == '\r';
            stands += (x == '\n' || x == '\r') && !pair;
            at = after ? at + 1 : at - 1;
        }
        beside = past ? beside : stands;
        parted = parted || stands > 1;
        const part_walk w = at != edge ? litryn_general_part_beside(c, s->body, at, after)
                                       : (part_walk){.id = LITRYN_SYNTAX_NONE};
        if (w.id == LITRYN_SYNTAX_NONE)
        {
            break;
        }
        /* A comment on a line of its own stands with the line's blanks. */
        const bool noted =
            w.info.kind == LITRYN_SYNTAX_COMMENT || w.info.kind == LITRYN_SYNTAX_TRIVIA;
        const bool object = litryn_general_call_stand(c, w.id, &w.info) == CALL_BESIDE;
        if (words && (noted || object))
        {
            needs = past ? needs : noted;
            at = after ? w.info.start + w.info.length : w.info.start;
            continue;
        }
        const bool text = !noted && (!litryn_general_paragraph_stop(c, w.id, &w.info) ||
                                     (words && within_paragraph(c, w.id, &w.info)));
        /* What takes no room before it is of the empty paragraph. */
        needs = object && !after ? 0 : text && !parted ? 2 : past ? needs : 1;
        break;
    }
    *line = beside != 0;
    return beside < needs ? needs - beside : 0;
}

/* Those before what is written at *at, which moves to its line's start where the spaces of that are
 * written again after them; on the line of what stands there, `indent`. */
static litryn_result line_before(const paragraph_break *k, const scope *s, bool words, span indent,
                                 size_t *at)
{
    bool line = false;
    const size_t missing = line_missing(k->c, s, *at, false, words, &line);
    if (!missing)
    {
        return LITRYN_OK;
    }
    const size_t start = line || words ? line_start(k->c, *at) : *at;
    const litryn_result r = lines(k, missing);
    indent = line ? (span){start, *at} : indent;
    *at = start;
    return r == LITRYN_OK ? append_source(k->c, &k->g->bytes, indent.start, indent.end) : r;
}

/* Those after it, what goes on on its line at `indent`, past the spaces there, *at. The closer of
 * a body written on lines keeps its own. */
static litryn_result line_after(const paragraph_break *k, const scope *s, bool words, span indent,
                                size_t *at)
{
    const general_context *const c = k->c;
    bool line = false;
    size_t missing = line_missing(c, s, *at, true, words, &line);
    const size_t closer = line_start(c, s->close_start);
    unsigned char x = 0;
    if (closer > s->open_end && closer <= *at && byte_at(c, closer - 1, &x) &&
        (x == '\n' || x == '\r'))
    {
        missing = 1;
        indent = (span){closer, *at};
    }
    else if (missing && !line)
    {
        while (byte_at(c, *at, &x) && (x == ' ' || x == '\t'))
        {
            ++*at;
        }
    }
    const litryn_result r = lines(k, missing);
    return r == LITRYN_OK && missing && !line
               ? append_source(c, &k->g->bytes, indent.start, indent.end)
               : r;
}

/* What parts `item` from the one before it, or a line ending where nothing does. */
static litryn_result item_gap(const paragraph_break *k, const scope *list, const scope *item)
{
    size_t gap = item->start;
    for (unsigned char x = 0; gap > list->open_end && byte_at(k->c, gap - 1, &x) && blank(x);)
    {
        --gap;
    }
    return gap < item->start ? append_source(k->c, &k->g->bytes, gap, item->start) : lines(k, 1);
}

/* Nothing of the paragraph in `unit`, a heading, a caption or an item, shows on one side of the
 * break: it stays as it is written, without the selection, and an empty paragraph, or an empty
 * item, stands beside it at `place`, `after` it or before it. */
static litryn_result break_beside(paragraph_break *k, const scope *unit, size_t place, bool after,
                                  const break_half h[2])
{
    const general_context *const c = k->c;
    litryn_vector *const bytes = &k->g->bytes;
    const scope *const holder = &k->paths[0]->at[k->level - 1];
    planned_edit cut = {h[0].at, h[1].at, bytes->length, 0};
    litryn_result r = LITRYN_OK;
    if (cut.start < cut.end && h[0].bare && h[1].bare)
    {
        size_t comment[2];
        const size_t text = blank_start(c, cut.start);
        const bool noted = text > unit->open_end && litryn_general_comment_at(c, text - 1, comment);
        cut.start = text <= unit->open_end ? unit->open_end
                    : noted                ? line_end(c, comment[1])
                                           : text;
        /* What stays goes on with the line after, where the comment's own has ended. */
        cut.end = cut.start == unit->open_end && blank_between(c, cut.end, unit->close_start)
                      ? unit->close_start
                  : noted && line_ends(c, cut.end) ? line_end(c, cut.end)
                                                   : cut.end;
    }
    size_t inner = k->common; /* The scopes round both ends stay open. */
    inner = h[0].depth < inner ? h[0].depth : inner;
    inner = h[1].depth < inner ? h[1].depth : inner;
    for (size_t i = h[0].depth; r == LITRYN_OK && i > inner; --i)
    {
        r = litryn_general_close_scope(c, &k->paths[0]->at[i - 1],
                                       i == k->paths[0]->depth ? k->spelled[0] : NULL, cut.start,
                                       false, bytes);
    }
    /* An item left with objects alone holds an empty paragraph too, which takes the caret. */
    r = r == LITRYN_OK && unit->item && h[0].bare && h[1].bare && !h[0].held && !h[1].held &&
                (h[0].stays || h[1].stays)
            ? atom(k->g, "\\blankline")
            : r;
    for (size_t i = inner; r == LITRYN_OK && i < h[1].depth; ++i)
    {
        r = litryn_general_open_scope(c, &k->paths[1]->at[i],
                                      i + 1 == k->paths[1]->depth ? k->spelled[1] : NULL, true,
                                      bytes);
    }
    cut.length = bytes->length - cut.offset;
    const size_t grown = cut.length - (cut.end - cut.start); /* Modulo. */
    planned_edit beside = {place, place, bytes->length, 0};
    span indent = litryn_general_level_indent(c, k->paths[0], k->level, h[0].at);
    size_t made = 0;
    for (int part = 0; r == LITRYN_OK && part < 3; ++part)
    {
        const int what = after ? part : 2 - part;
        if (what == 0)
        {
            r = after ? write_notes(c, k->g, holder, cut.start, cut.end, &indent, NOTES_BELOW) : r;
        }
        else if (what == 1)
        {
            r = after ? r : write_notes(c, k->g, holder, cut.start, cut.end, &indent, NOTES_BELOW);
            r = r != LITRYN_OK ? r : unit->item ? item_gap(k, holder, unit) : parted(k, indent);
        }
        else
        {
            r = r == LITRYN_OK && !after && !unit->item
                    ? line_before(k, holder, false, indent, &beside.start)
                    : r;
            made = bytes->length - beside.offset;
            r = r != LITRYN_OK ? r
                : unit->item   ? append_source(c, bytes, unit->start, unit->open_end)
                               : atom(k->g, "\\blankline");
            made = unit->item ? bytes->length - beside.offset : made;
            r = r == LITRYN_OK && unit->item ? append(bytes, "}", 1) : r;
            r = r == LITRYN_OK && after && !unit->item
                    ? line_after(k, holder, false, indent, &beside.end)
                    : r;
        }
    }
    beside.length = bytes->length - beside.offset;
    if (!after)
    {
        k->edits[k->count++] = beside;
    }
    if (cut.start < cut.end || cut.length)
    {
        k->edits[k->count++] = cut;
    }
    if (after)
    {
        k->edits[k->count++] = beside;
        k->caret = place + grown + made;
        k->kind = unit->item ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                             : LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    else
    {
        k->caret = cut.start + beside.length + cut.length;
    }
    return r;
}

/* Whether the body `id` of an item shows nothing but one empty paragraph's marker at most, counted
 * in *markers. */
static bool item_bare(const general_context *c, size_t id, size_t *markers)
{
    bool bare = true;
    for (size_t part = first_child(c, id); bare && part != LITRYN_SYNTAX_NONE;
         part = next_sibling(c, part))
    {
        litryn_syntax_node_info info;
        if (node(c, part, &info) != LITRYN_OK)
        {
            return false;
        }
        if (info.kind == LITRYN_SYNTAX_PARAGRAPH || info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            bare = item_bare(c, part, markers);
        }
        else if (marker_at(c, part, &info))
        {
            bare = ++*markers < 2;
        }
        else
        {
            bare = info.kind == LITRYN_SYNTAX_TOKEN || info.kind == LITRYN_SYNTAX_BLANK_LINE ||
                   part_bare(c, part, &info, info.start, info.start + info.length, false);
        }
    }
    return bare;
}

/* What the body of `item`, or of the list that is all of, which shows nothing, leaves in its place,
 * each on a line of its own: its comments and the objects standing free in it, and an empty
 * paragraph, where its own stands or after them. *marker is where that is in the plan's bytes,
 * *kept whether anything else is, *noted whether a comment ends it. */
static litryn_result item_left(const paragraph_break *k, const scope *item, span indent,
                               size_t *marker, bool *kept, bool *noted)
{
    const general_context *const c = k->c;
    litryn_vector *const bytes = &k->g->bytes;
    litryn_result r = LITRYN_OK;
    bool line = false;
    *kept = *noted = false;
    *marker = SIZE_MAX;
    for (size_t at = item->open_end; r == LITRYN_OK && at <= item->close_start;)
    {
        size_t held[2] = {at, at};
        size_t past = at;
        r = litryn_general_past_marker(c, at, &past);
        const bool own = *marker == SIZE_MAX && (past > at || at == item->close_start);
        const bool comment = !own && litryn_general_comment_at(c, at, held);
        held[1] = own || comment ? held[1] : past_unshown(c, at, false);
        if (r != LITRYN_OK || (held[1] <= at && !own))
        {
            ++at;
            continue;
        }
        r = line ? lines(k, 1) : r;
        r = r == LITRYN_OK && line ? append_source(c, bytes, indent.start, indent.end) : r;
        const size_t start = bytes->length;
        r = r != LITRYN_OK ? r
            : own          ? atom(k->g, "\\blankline")
                           : append_source(c, bytes, held[0], held[1]);
        *marker = own ? start : *marker;
        if (!own)
        {
            notes_held(k->g, start);
        }
        *kept = *kept || !own;
        *noted = comment;
        line = true;
        at = own ? past + (past == at) : held[1];
    }
    return r;
}

/* Whether a part of that kind is blank, or a comment, which stands with its line's blanks in one.
 */
static bool shows_nothing(litryn_syntax_kind kind)
{
    return kind == LITRYN_SYNTAX_TRIVIA || kind == LITRYN_SYNTAX_SOFT_NEWLINE ||
           kind == LITRYN_SYNTAX_BLANK_LINE || kind == LITRYN_SYNTAX_COMMENT;
}

/* What the body of `list` holds beside the place `at` in it, after it or before it, but for blanks
 * and comments: its extent, false for nothing. *item, with a scope for it, whether that is an item.
 */
static bool list_part(const general_context *c, const scope *list, size_t at, bool after, span *out,
                      scope *item)
{
    part_walk w = litryn_general_part_beside(c, list->body, at, after);
    while (w.id != LITRYN_SYNTAX_NONE && shows_nothing(w.info.kind))
    {
        litryn_general_part_next(c, &w);
    }
    if (w.id == LITRYN_SYNTAX_NONE || w.info.kind == LITRYN_SYNTAX_TOKEN ||
        w.info.kind == LITRYN_SYNTAX_MISSING)
    {
        return false;
    }
    *out = (span){w.info.start, w.info.start + w.info.length};
    *item = litryn_general_scope_of(c, w.id, &w.info, item) ? *item : (scope){0};
    return true;
}

/* Whether an item of `list` stands on that side of the place `at`. */
static bool item_beside(const general_context *c, const scope *list, size_t at, bool after)
{
    scope item = {0};
    span part;
    while (!item.item && list_part(c, list, at, after, &part, &item))
    {
        at = after ? part.end : part.start;
    }
    return item.item;
}

/* A `\\block` opened with the item `s`'s own options, its style first, a `\\block`'s subject:
 * nothing where it has none but its id, its marker's and its start indent, its list's step, which
 * are the item's. */
static litryn_result open_block(const general_context *c, const scope *s, litryn_vector *out)
{
    static const char *const style[] = {"style"};
    static const char *const others[] = {"style", "id", "marker", "marker-gap", "start-indent"};
    size_t list = first_child(c, s->node);
    litryn_syntax_node_info info;
    while (list != LITRYN_SYNTAX_NONE &&
           (node(c, list, &info) != LITRYN_OK || info.kind != LITRYN_SYNTAX_ARGUMENTS))
    {
        list = next_sibling(c, list);
    }
    litryn_result r = LITRYN_OK;
    bool any = false;
    for (int pass = 0; list != LITRYN_SYNTAX_NONE && pass < 2; ++pass)
    {
        for (size_t option = first_child(c, list); r == LITRYN_OK && option != LITRYN_SYNTAX_NONE;
             option = next_sibling(c, option))
        {
            char word[GENERAL_NAME];
            litryn_syntax_node_info name;
            if (node(c, option, &info) != LITRYN_OK || info.kind != LITRYN_SYNTAX_BINDING ||
                node(c, first_child(c, option), &name) != LITRYN_OK)
            {
                continue;
            }
            const size_t length = name.length <= GENERAL_NAME ? name.length : 0;
            r = litryn_source_copy(c->source, c->revision, name.start, length, word);
            const bool other = !name_is(word, length, others, sizeof(others) / sizeof(*others));
            if (r != LITRYN_OK || !(pass ? other : name_is(word, length, style, 1)))
            {
                continue;
            }
            r = pass ? LITRYN_OK : node(c, last_child(c, option), &info);
            r = r == LITRYN_OK ? append(out, any ? ", " : "\\block(", any ? 2 : 7) : r;
            r = r == LITRYN_OK ? append_source(c, out, info.start, info.start + info.length) : r;
            any = true;
        }
    }
    return r == LITRYN_OK && any ? append(out, "){", 2) : r;
}

/* The planned edit *e from its start to `end`, of what the plan wrote last; the next begins at
 * `next`. */
static litryn_result edit_ends(const paragraph_break *k, planned_edit *e, size_t end, size_t next,
                               litryn_vector *edits)
{
    e->end = end;
    e->length = k->g->bytes.length - e->offset;
    const litryn_result r =
        e->start < e->end || e->length ? litryn_vector_push(edits, e, sizeof(*e)) : LITRYN_OK;
    *e = (planned_edit){next, next, k->g->bytes.length, 0};
    return r;
}

/* Whether nothing but blanks stands before `at` on its line. */
static bool starts_line(const general_context *c, size_t at)
{
    const size_t line = line_start(c, at);
    unsigned char x = '\n';
    return !line || (byte_at(c, line - 1, &x) && (x == '\n' || x == '\r'));
}

/* Takes back the indentation that stands before what the edit *e writes next, which brings its own.
 */
static void unindented(const paragraph_break *k, planned_edit *e)
{
    const char *const bytes = k->g->bytes.data;
    size_t *const length = &k->g->bytes.length;
    while (*length > e->offset && (bytes[*length - 1] == ' ' || bytes[*length - 1] == '\t'))
    {
        --*length;
    }
    if (*length == e->offset && starts_line(k->c, e->start))
    {
        e->start = line_start(k->c, e->start);
    }
}

/* Whether [at, end) would begin with a comment at the start of a line, as text elsewhere does not.
 */
static bool opens_comment(const general_context *c, size_t at, size_t end)
{
    unsigned char x[3] = {0, 0, ' '};
    size_t comment[2];
    return at + 2 <= end && byte_at(c, at, &x[0]) && byte_at(c, at + 1, &x[1]) && x[0] == '-' &&
           x[1] == '-' && (at + 2 == end || (byte_at(c, at + 2, &x[2]) && blank(x[2]))) &&
           !litryn_general_comment_at(c, at, comment);
}

/* What stands in `list` from *past up to `to`, no item of it, stays there in the body that holds
 * the list, the comments before each on lines of their own. *past ends the last, *any for one. */
static litryn_result others_stay(paragraph_break *k, const scope *list, size_t to, span indent,
                                 size_t *past, planned_edit *e, litryn_vector *edits, bool *any)
{
    const general_context *const c = k->c;
    litryn_result r = LITRYN_OK;
    scope unused;
    span part;
    size_t held[2];
    *any = false;
    while (r == LITRYN_OK && list_part(c, list, *past, true, &part, &unused) && part.start < to)
    {
        const bool apart = *any && !comment_in(c, 0, *past, part.start, held);
        r = *any && !apart ? lines(k, 1) : r;
        r = r == LITRYN_OK && *any && !apart
                ? append_source(c, &k->g->bytes, indent.start, indent.end)
                : r;
        r = r == LITRYN_OK ? write_notes(c, k->g, list - 1, *past, part.start, &indent, NOTES_ABOVE)
                           : r;
        r = r == LITRYN_OK ? edit_ends(k, e, apart ? e->start : part.start, part.end, edits) : r;
        *past = part.end;
        *any = true;
    }
    return r;
}

/* The items of `list` from `first` to `last` leave it: what each holds is of the body that holds
 * the list, in a `\\block` of the item's own options, and one that shows nothing an empty paragraph
 * past the comments and the objects standing free it holds. The list closes before them and opens
 * again after them, as it is written, where other items stand on that side. A comment on the line
 * an item ends on goes below its text, one on that of the list's opener with the list that goes on
 * after them, any other above the item it stands before; what else stands in what leaves stays
 * there as it is. The caret `at`, in the first of them, stays at what it stood beside. */
static litryn_result items_leave(paragraph_break *k, const scope *list, const scope *first,
                                 const scope *last, size_t at, litryn_vector *edits)
{
    const general_context *const c = k->c;
    litryn_vector *const bytes = &k->g->bytes;
    const scope *const holder = list - 1;
    const size_t level = (size_t)(list - k->paths[0]->at);
    const size_t atoms = k->g->atoms.length;
    const size_t made = edits->length;
    span indent = litryn_general_level_indent(c, k->paths[0], level, first->start);
    scope item = *first;
    scope unused;
    span beside;
    size_t comment[2];
    size_t held[2];
    const bool before = item_beside(c, list, first->start, false);
    const bool after = item_beside(c, list, last->end, true);
    const size_t opened = before && list_part(c, list, first->start, false, &beside, &unused)
                              ? beside.end
                              : list->open_end;
    const bool behind = comment_behind(c, opened, comment);
    size_t past = behind && (before || after) ? comment[1] : opened; /* What stays ends there. */
    planned_edit e = {before ? past : list->start, 0, bytes->length, 0};
    const size_t head = list_part(c, list, past, true, &beside, &unused) ? beside.start : past;
    const bool noted =
        comment_in(c, 0, past, head, held) ||
        (head == item.start && litryn_general_comment_at(c, blank_end(c, item.open_end), held));
    litryn_result r = LITRYN_OK;
    if (before)
    {
        size_t closer = behind ? closer_line(c, list) : closer_from(c, list, past, false);
        r = behind && closer == list->close_start ? lines(k, 1) : r;
        closer = behind ? closer : line_start(c, closer);
        r = r == LITRYN_OK ? append_source(c, bytes, closer, list->end) : r;
        r = r == LITRYN_OK ? parted(k, indent) : r;
    }
    else
    {
        r = line_before(k, holder, true, indent, &e.start);
        if (r == LITRYN_OK && noted && bytes->length == e.offset && !starts_line(c, e.start))
        {
            r = lines(k, 1);
            r = r == LITRYN_OK ? append_source(c, bytes, indent.start, indent.end) : r;
        }
    }
    bool shield = false;      /* The caret goes before the backslash of the first one's hyphens. */
    size_t marker = SIZE_MAX; /* The first one's empty paragraph, and its end where it is all. */
    size_t alone = SIZE_MAX;
    bool others = false; /* What is no item stands before the item, or below the last. */
    for (bool one = true; r == LITRYN_OK && item.item; one = false)
    {
        size_t markers = 0;
        r = others_stay(k, list, item.start, indent, &past, &e, edits, &others);
        r = r == LITRYN_OK && others ? parted(k, indent) : r;
        r = r == LITRYN_OK ? write_notes(c, k->g, holder, past, item.start, &indent, NOTES_ABOVE)
                           : r;
        const size_t text = bytes->length;
        r = r == LITRYN_OK ? open_block(c, &item, bytes) : r;
        if (r == LITRYN_OK && bytes->length > text)
        {
            r = edit_ends(k, &e, item.open_end, item.end, edits);
        }
        else if (r == LITRYN_OK && item_bare(c, item.body, &markers))
        {
            size_t stands = 0;
            bool more = false;
            bool ended = false;
            r = item_left(k, &item, indent, &stands, &more, &ended);
            marker = one ? stands : marker;
            alone = one && !more && !others && text == e.offset ? bytes->length : alone;
        }
        else if (r == LITRYN_OK)
        {
            const size_t words = blank_end(c, item.open_end);
            const size_t end = noted_text(c, item.close_start);
            const bool hyphens = opens_comment(c, words, end);
            /* The spaces before them on the opener's line are the text's; an indentation goes, but
             * that of a comment they begin with, which stands as far in as they do. */
            const bool led = litryn_general_comment_at(c, words, held);
            const size_t line = line_start(c, words);
            const size_t from = line == item.open_end ? item.open_end : led ? line : words;
            shield = shield || (one && hyphens && at <= words);
            if (led)
            {
                unindented(k, &e);
            }
            r = hyphens ? append_source(c, bytes, from, words) : r;
            r = r == LITRYN_OK && hyphens ? append(bytes, "\\", 1) : r;
            r = r == LITRYN_OK ? edit_ends(k, &e, hyphens ? words : from, end, edits) : r;
        }
        past = comment_behind(c, item.end, comment) ? comment[1] : item.end;
        r = r == LITRYN_OK ? write_notes(c, k->g, holder, item.end, past, &indent, NOTES_BELOW) : r;
        if (item.start == last->start)
        {
            break;
        }
        for (size_t next = item.end; list_part(c, list, next, true, &beside, &item) && !item.item;
             next = beside.end)
        {
        }
        r = r == LITRYN_OK ? parted(k, indent) : r;
    }
    if (r == LITRYN_OK && !after && list_part(c, list, past, true, &beside, &unused))
    {
        alone = SIZE_MAX;
        r = parted(k, indent);
        r = r == LITRYN_OK
                ? others_stay(k, list, list->close_start, indent, &past, &e, edits, &others)
                : r;
    }
    const size_t stop = blank_end(c, past); /* What the list goes on with, or closes with. */
    if (r == LITRYN_OK && after)
    {
        const size_t line = line_start(c, stop);
        const bool headed = comment_behind(c, list->open_end, comment);
        size_t end = stop;
        r = parted(k, indent);
        r = r == LITRYN_OK ? append_source(c, bytes, list->start, list->open_end) : r;
        if (r == LITRYN_OK && headed && !before)
        {
            const size_t start = bytes->length;
            r = append_source(c, bytes, list->open_end, comment[1]);
            notes_held(k->g, start);
        }
        const bool lined =
            opener_line(c, list) > list->open_end || litryn_general_comment_at(c, stop, comment);
        if ((headed || lined) && line > past && starts_line(c, stop))
        {
            /* Its line stays as it is written, with the line ending before it. */
            unsigned char x[2] = {0, 0};
            (void)(byte_at(c, line - 1, &x[1]) && line - 1 > past && byte_at(c, line - 2, &x[0]));
            end = line - (x[0] == '\r' && x[1] == '\n' ? 2 : 1);
        }
        else if (r == LITRYN_OK)
        {
            r = headed ? lines(k, 1)
                       : append_source(c, bytes, list->open_end, blank_end(c, list->open_end));
        }
        r = r == LITRYN_OK ? edit_ends(k, &e, end, end, edits) : r;
    }
    else if (r == LITRYN_OK)
    {
        r = write_notes(c, k->g, holder, past, list->close_start, &indent, NOTES_BELOW);
        const size_t written = bytes->length;
        const bool ended = written > e.offset
                               ? ends_noted(k->g)
                               : e.start && litryn_general_comment_at(c, e.start - 1, comment);
        size_t end = list->end;
        if (alone == written && !before && (level == 1 || holder->line) &&
            blank_between(c, holder->open_end, list->start) &&
            blank_between(c, list->end, holder->close_start))
        {
            /* The list was all its body held: that is one empty line of its own. */
            bytes->length = e.offset;
            k->g->atoms.length = atoms;
            marker = SIZE_MAX;
            at = holder->open_end;
            e.start = k->undone ? list->start : at;
            end = k->undone ? list->end : holder->close_start;
        }
        else
        {
            unsigned char next = '\n';
            r = r == LITRYN_OK ? line_after(k, holder, true, indent, &end) : r;
            r = r == LITRYN_OK && ended && bytes->length == written && byte_at(c, end, &next) &&
                        next != '\n' && next != '\r'
                    ? lines(k, 1)
                    : r;
            r = r == LITRYN_OK && bytes->length > written && opens_comment(c, end, SIZE_MAX)
                    ? append(bytes, "\\", 1)
                    : r;
        }
        r = r == LITRYN_OK ? edit_ends(k, &e, end, end, edits) : r;
    }
    if (r != LITRYN_OK || edits->length == made)
    {
        return r;
    }
    size_t body = at;
    r = litryn_general_past_marker(c, at, &body);
    /* The edit its words begin after, or its empty paragraph is in. */
    const planned_edit *own = (const planned_edit *)edits->data + made;
    const planned_edit *const end = (const planned_edit *)edits->data + edits->length;
    k->caret = 0;
    for (; own + 1 < end && (marker != SIZE_MAX ? own[1].offset <= marker : own[1].start < at);
         ++own)
    {
        k->caret += own->length - (own->end - own->start);
    }
    if (marker != SIZE_MAX)
    {
        k->caret += own->start + (marker - own->offset);
        k->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
        return r;
    }
    k->caret += at < own->start ? at
                : at < own->end ? own->start + own->length
                                : at + own->length - (own->end - own->start) - shield;
    k->kind = body > at ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
              : blank_between(c, first->open_end, first->close_start)
                  ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                  : LITRYN_AUTHORED_EDIT_POST_TEXT;
    return r;
}

/* Enter in an item that shows nothing: its list ends there, which is the whole plan. */
static litryn_result break_list(paragraph_break *k, const scope *list, const scope *item, size_t at)
{
    litryn_vector edits = {0};
    litryn_result r =
        litryn_vector_init(&edits, k->c->allocator, sizeof(planned_edit), _Alignof(planned_edit));
    r = r == LITRYN_OK ? items_leave(k, list, item, item, at, &edits) : r;
    r = r == LITRYN_OK ? commit_plan(k->c, edits.data, edits.length, k->caret,
                                     LITRYN_AUTHORED_EDIT_BEFORE_NEXT, k->kind, k->g, k->planned)
                       : r;
    litryn_vector_destroy(&edits);
    return r;
}

/* Where the words of a paragraph that begins at `at` stand: past the blanks, the comments, the
 * objects that take no room and the openings of inline commands before them. */
static size_t words_start(const general_context *c, size_t at)
{
    for (;;)
    {
        size_t comment[2];
        const size_t text = blank_end(c, at);
        at = litryn_general_comment_at(c, text, comment) ? comment[1] : past_unshown(c, text, true);
        if (at == text)
        {
            return text;
        }
    }
}

/* Whether the body of `s` holds items, not paragraphs. */
static bool holds_items(const general_context *c, const scope *s)
{
    static const char *const list[] = {"list"};
    char name[GENERAL_NAME];
    return name_is(name, litryn_general_command_name(c, s->node, name), list, 1);
}

/* The two halves, each as `h` says: the first's scopes closed, the comments held, what parts them,
 * the second's scopes opened again. The objects that take no room beside what goes stay: those
 * after it end the first half's text, the others and those of a half with no text are the
 * second's. `typed` bytes stand at the first's end, of an edit that leaves the two apart. */
static litryn_result break_between(paragraph_break *k, const scope *unit, size_t a, size_t b,
                                   break_half h[2], size_t typed)
{
    const general_context *const c = k->c;
    litryn_vector *const bytes = &k->g->bytes;
    const scope_path *const pa = k->paths[0];
    const scope_path *const pb = k->paths[1];
    const size_t level = k->level;
    const scope *const holder = &pa->at[level - 1];
    /* The scopes the second half opens again start below a caption, whose rest is a paragraph
     * after its figure. */
    const size_t opened = unit && unit->caption ? level + 2 : level;
    /* An empty paragraph stands outside the inline commands round it, one of a list as an item. */
    size_t stands = h[1].depth;
    while (stands > opened && pb->at[stands - 1].kind == SCOPE_INLINE)
    {
        --stands;
    }
    const bool vacant = h[1].kind == HALF_MARKER && holds_items(c, &pb->at[stands - 1]);
    const bool item = !(unit && unit->caption) && level < pa->depth && pa->at[level].item &&
                      h[0].depth > level &&
                      (level < h[1].depth ? level < pb->depth && pb->at[level].item : vacant);
    span indent = litryn_general_level_indent(c, pa, level, a == b ? h[1].at : a);
    /* Of the line it goes on with, what stands before it there. */
    indent.end = a == b && indent.start <= h[1].at && h[1].at < indent.end ? h[1].at : indent.end;
    size_t comment[2];
    unsigned char next = 0;
    planned_edit e = {h[0].at, h[1].at, bytes->length - typed, 0};
    litryn_result r = LITRYN_OK;
    size_t text = h[0].depth; /* The first half's body, out of the inline commands. */
    while (text > level &&
           (pa->at[text - 1].kind == SCOPE_INLINE || pa->at[text - 1].kind == SCOPE_LITERAL))
    {
        --text;
    }
    const span before = {e.start, a < e.end ? a : e.end};
    const span after = {b > e.start ? b : e.start, e.end};
    size_t past = 0;
    const bool stay = h[0].kind == HALF_TEXT && pa->at[text - 1].kind != SCOPE_VERBATIM;
    const bool objects = object_from(c, before.start, before.end, &past) < before.end ||
                         object_from(c, after.start, after.end, &past) < after.end;
    if (objects && !stay && (h[1].kind == HALF_EMPTY || h[1].kind == HALF_NOTES))
    {
        h[1].kind = HALF_MARKER;
    }
    if (h[0].kind == HALF_MARKER)
    {
        r = line_before(k, &pa->at[h[0].depth - 1], false, indent, &e.start);
        r = r == LITRYN_OK ? atom(k->g, "\\blankline") : r;
    }
    else if (e.start && litryn_general_comment_at(c, e.start - 1, comment) &&
             (h[0].kind == HALF_NOTES ? closer_from(c, &pa->at[h[0].depth - 1], e.start, true) ==
                                            pa->at[h[0].depth - 1].close_start
                                      : objects && stay))
    {
        r = lines(k, 1); /* The comment's own. */
    }
    r = r == LITRYN_OK && k->spaced ? append(bytes, " ", 1) : r;
    const bool next_to = h[0].kind == HALF_TEXT && !typed;
    for (size_t i = h[0].depth; r == LITRYN_OK && i > text; --i)
    {
        r = litryn_general_close_scope(c, &pa->at[i - 1], i == pa->depth ? k->spelled[0] : NULL,
                                       h[0].at, next_to && i == h[0].depth, bytes);
    }
    r = r == LITRYN_OK && stay ? objects_kept(c, after, bytes) : r;
    /* What the selection held of comments stays in the blocks that close and those that open again,
     * the others stand between. A caption's figure closes with those behind it. */
    const scope *const caption = unit && unit->caption ? unit : NULL;
    const size_t reopens = opened > k->common ? opened : k->common;
    const size_t blocks =
        reopens < h[1].depth && pb->at[reopens].kind == SCOPE_BLOCK ? pb->at[reopens].start : e.end;
    size_t from = e.start;
    r = r == LITRYN_OK
            ? close_blocks(c, k->g, pa, text, caption ? level + 1 : level, h[0].at,
                           next_to && text == h[0].depth, h[0].kind == HALF_EMPTY, &from, e.end)
            : r;
    span noted = indent;
    if (r == LITRYN_OK && caption)
    {
        const scope *const figure = caption - 1;
        span held = litryn_general_level_indent(c, pa, level + 1, h[0].at);
        r = write_notes(c, k->g, figure, caption->end, figure->close_start, &held, NOTES_BEHIND);
        r = r == LITRYN_OK ? close_noted(c, k->g, figure, indent, h[0].at, false) : r;
        from = figure->end;
    }
    r = r == LITRYN_OK ? write_notes(c, k->g, holder, from, blocks, &noted,
                                     from != e.start ? NOTES_BEHIND : NOTES_BELOW)
                       : r;
    /* The line ending before a comment that a paragraph's rest starts with is the break's second.
     */
    const bool ended = !item && h[1].kind == HALF_TEXT && h[1].depth == level &&
                       line_ends(c, e.end) &&
                       litryn_general_comment_at(c, blank_end(c, e.end), comment);
    while (ended && byte_at(c, e.end, &next) && (next == ' ' || next == '\t'))
    {
        ++e.end;
    }
    r = r != LITRYN_OK ? r
        : item         ? item_gap(k, holder, &pa->at[level])
                       : lines(k, ended      ? 1
                                  : k->lined ? 3
                                             : 2);
    r = r == LITRYN_OK && !item && !ended ? append_source(c, bytes, indent.start, indent.end) : r;
    /* A heading begins with its words: the objects that would come before them stand before it. */
    const bool heading = opened < h[1].depth && pb->at[opened].single && h[1].kind == HALF_TEXT;
    for (size_t object = e.end; r == LITRYN_OK && heading; e.end = past)
    {
        object = blank_end(c, e.end);
        past = past_unshown(c, object, false);
        if (past == object)
        {
            break;
        }
        r = append_source(c, bytes, object, past);
        r = r == LITRYN_OK ? lines(k, 1) : r;
        r = r == LITRYN_OK ? append_source(c, bytes, indent.start, indent.end) : r;
    }
    size_t rest = 0;
    for (size_t i = opened; r == LITRYN_OK; ++i)
    {
        if (i == stands && h[1].kind == HALF_MARKER)
        {
            rest = bytes->length - e.offset + (vacant ? strlen("\\item{") : 0);
            r = vacant ? append(bytes, "\\item{", strlen("\\item{")) : atom(k->g, "\\blankline");
            r = r == LITRYN_OK && vacant && objects && !stay ? atom(k->g, "\\blankline") : r;
            r = r == LITRYN_OK ? objects_kept(c, before, bytes) : r;
            r = r == LITRYN_OK && !stay ? objects_kept(c, after, bytes) : r;
            r = r == LITRYN_OK && vacant ? append(bytes, "}", 1) : r;
            k->kind = typed                           ? k->kind
                      : vacant && !(objects && !stay) ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                                                      : LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            if (r == LITRYN_OK && stands < h[1].depth)
            {
                r = lines(k, 2);
                r = r == LITRYN_OK ? append_source(c, bytes, indent.start, indent.end) : r;
            }
            else if (r == LITRYN_OK && !vacant && !k->marker)
            {
                r = line_after(k, &pb->at[stands - 1], false, indent, &e.end);
            }
        }
        if (r != LITRYN_OK || i >= h[1].depth)
        {
            break;
        }
        const scope *const s = &pb->at[i];
        /* Its text needs no line of its own where it has none, or has one. */
        const bool none =
            i + 1 == h[1].depth &&
            (h[1].kind == HALF_EMPTY || h[1].kind == HALF_NOTES ||
             (h[1].kind == HALF_TEXT && s->kind == SCOPE_BLOCK && line_ends(c, h[1].at)));
        if (i < k->common && s->single)
        {
            r = heading_header(c, s->node, bytes);
            r = r == LITRYN_OK && !none ? append_source(c, bytes, s->open_end, opener_line(c, s))
                                        : r;
        }
        else
        {
            bool held = false;
            r = i >= reopens && s->kind == SCOPE_BLOCK
                    ? open_noted(c, k->g, s,
                                 i + 1 < h[1].depth && pb->at[i + 1].kind == SCOPE_BLOCK
                                     ? pb->at[i + 1].start
                                     : e.end,
                                 litryn_general_level_indent(c, pb, i + 1, b), &held)
                    : r;
            r = r != LITRYN_OK || held ? r
                : i + 1 == pb->depth && k->spelled[1]
                    ? litryn_general_open_scope(c, s, k->spelled[1], true, bytes)
                : none ? litryn_general_open_scope(c, s, NULL, false, bytes)
                       : litryn_general_reopen_scope(c, s, b, bytes);
        }
    }
    if (h[1].kind != HALF_MARKER)
    {
        r = r == LITRYN_OK ? objects_kept(c, before, bytes) : r;
        rest = bytes->length - e.offset;
    }
    if (h[1].kind == HALF_NOTES)
    {
        /* On an empty line below comments the caret is that line's. */
        span below;
        litryn_general_notes_alone(c, h[1].at, pb->at[h[1].depth - 1].close_start, &below);
        rest += below.start < below.end ? below.end - h[1].at : 0;
        k->kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
    else if (h[1].kind != HALF_MARKER && !typed && pb->at[h[1].depth - 1].kind != SCOPE_LITERAL &&
             pb->at[h[1].depth - 1].kind != SCOPE_VERBATIM)
    {
        /* Before the words, for Source too, which is told where the caret stands. */
        const span gone = k->ending_past;
        rest += words_start(c, e.end) - e.end;
        rest -= gone.start < gone.end ? gone.end - (e.end > gone.start ? e.end : gone.start) : 0;
    }
    e.length = bytes->length - e.offset;
    k->edits[k->count++] = e;
    k->caret = e.start + rest;
    if (r == LITRYN_OK && unit && unit->caption)
    {
        /* The closers of the caption and of its figure where they stood. */
        const planned_edit closers = {closer_line(c, unit), unit[-1].end, bytes->length, 0};
        k->edits[k->count++] = closers;
    }
    return r;
}

/* The caret *at in text, moved out of the inline commands, `level` scopes deep or more, that leave
 * only blanks on a side of it: they stay whole on the other. *depth is how deep it stands. */
static void caret_past(const general_context *c, const scope_path *path, size_t level, size_t *at,
                       size_t *depth)
{
    for (int side = 0; side < 2; ++side)
    {
        const size_t from = *at;
        for (const scope *s = &path->at[*depth - 1];
             *depth > level && s->kind == SCOPE_INLINE && !s->literal &&
             (side ? blank_between(c, s->open_end, *at) : blank_between(c, *at, s->close_start));
             --s)
        {
            *at = side ? s->start : s->end;
            --*depth;
        }
        if (*at != from)
        {
            return;
        }
    }
}

/* A caret beside a line ending of its text, which is a space there and stays one for a join: the
 * break stands after it, before the indentation of the line it begins. Where scopes part, a space
 * ends the first half in its place, but by a comment, whose line it ends or begins. Beside one the
 * text's paragraph parts in its place. One after objects that take no room, where the second half
 * would begin with them and it would show nothing, moves before them; before a heading's rest,
 * which those objects do not begin, so do spaces. */
static void line_parted(paragraph_break *k, const scope_path *path, break_half h[2])
{
    const general_context *const c = k->c;
    const size_t from = blank_start(c, h[0].at);
    const size_t to = blank_end(c, h[0].at);
    size_t comment[2];
    bool line = false;
    for (size_t at = from; at < to && !line; ++at)
    {
        line = line_ends(c, at);
    }
    const bool noted = (from && litryn_general_comment_at(c, from - 1, comment)) ||
                       litryn_general_comment_at(c, to, comment);
    const bool parts = h[0].depth > k->level;
    if (path->at[h[0].depth - 1].literal)
    {
        return;
    }
    if (line && !(parts && noted))
    {
        k->spaced = parts;
        h[0].at = parts || noted ? from : line_start(c, to);
        h[1].at = parts || noted ? to : h[0].at;
    }
    else if (!line)
    {
        size_t past = h[0].at;
        for (size_t next = past_unshown(c, past, false); next > past;
             next = past_unshown(c, past, false))
        {
            past = next;
        }
        const size_t text = blank_end(c, past);
        const bool heading = parts && path->at[k->level].single && past < text;
        if (past > h[0].at && (line_ends(c, past) || heading) &&
            !litryn_general_comment_at(c, text, comment))
        {
            k->spaced = parts;
            k->lined = !parts;
            k->ending_past = (span){past, text};
        }
    }
}

/* Enter in a text that holds nothing, objects standing free aside: two empty paragraphs go where
 * its first words would, at `at`, the caret in the second. */
static litryn_result break_vacant(paragraph_break *k, size_t at)
{
    static const char marker[] = "\\blankline" LITRYN_EDIT_NAME_END;
    const general_context *const c = k->c;
    char *indent = NULL;
    size_t width = 0;
    bool blank_line = false;
    litryn_vector both = {0};
    litryn_result r = litryn_vector_init(&both, c->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_form_line_indent(c->source, c->revision, c->allocator, at, &indent,
                                                 &width, &blank_line)
                       : r;
    r = r == LITRYN_OK ? append(&both, marker, sizeof(marker) - 1) : r;
    r = r == LITRYN_OK ? append(&both, k->g->ending, strlen(k->g->ending)) : r;
    r = r == LITRYN_OK ? append(&both, k->g->ending, strlen(k->g->ending)) : r;
    r = r == LITRYN_OK && width ? append(&both, indent, width) : r;
    litryn_form_indent_release(c->allocator, indent, width);
    const size_t second = both.length;
    r = r == LITRYN_OK ? append(&both, marker, sizeof(marker) - 1) : r;
    planned_edit e = {at, at, k->g->bytes.length, 0};
    size_t lead = 0;
    r = r == LITRYN_OK ? litryn_form_line(c->source, c->revision, c->allocator, at, at, false,
                                          both.data, both.length, &k->g->bytes, &lead)
                       : r;
    r = r == LITRYN_OK ? written(k->g, lead, lead + both.length) : r;
    litryn_vector_destroy(&both);
    e.length = k->g->bytes.length - e.offset;
    k->edits[k->count++] = e;
    k->caret = at + lead - e.offset + second;
    k->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    return r;
}

/* Whether a call that is no part of a text ends at the place `at` of the body `id`, or, `after`,
 * starts there: displayed maths, whose line takes a caret at both its edges. */
static bool call_beside(const general_context *c, size_t id, size_t at, bool after)
{
    const part_walk w = litryn_general_part_beside(c, id, at, after);
    return w.id != LITRYN_SYNTAX_NONE && w.info.kind == LITRYN_SYNTAX_CONSTRUCT &&
           litryn_general_paragraph_stop(c, w.id, &w.info) && !marker_at(c, w.id, &w.info) &&
           (after ? w.info.start : w.info.start + w.info.length) == at;
}

/* Enter over [a, b), or at the caret `a`: what the selection holds goes, and each half keeps its
 * scopes. */
static litryn_result plan_break(paragraph_break *k, size_t a, size_t b, size_t a_blocks,
                                size_t b_blocks)
{
    const general_context *const c = k->c;
    const scope_path *const pa = k->paths[0];
    const scope_path *const pb = k->paths[1];
    const bool marker = k->marker;
    const bool caret = a == b || marker;
    const scope *const in = &pa->at[pa->depth - 1];
    litryn_result r = LITRYN_OK;
    const size_t first = before_free(c, a);
    if (a == b && !in->literal && !in->single && !in->title && !in->caption && !in->item &&
        blank_between(c, a, in->close_start) &&
        (blank_between(c, in->open_end, first) ||
         (first < a && noted_end(c, in->open_end, first) == first)))
    {
        bool own = false;
        r = litryn_general_vacant_line(c, in, a, true, &a, &own);
        if (r != LITRYN_OK || own)
        {
            return r == LITRYN_OK ? break_vacant(k, a) : r;
        }
        b = a;
    }
    break_half h[2] = {{.at = marker ? b : a, .depth = pa->depth, .bare = marker, .held = marker},
                       {.at = b, .depth = pb->depth, .bare = marker}};
    if (!marker)
    {
        half_read(c, pa, false, &h[0]);
        half_read(c, pb, true, &h[1]);
    }
    if (a == b && h[1].bare && !in->literal)
    {
        /* At displayed maths' edge the caret is of its line: at the end of that, or its start. */
        size_t text = a;
        for (unsigned char x = 0; byte_at(c, text, &x) && (x == ' ' || x == '\t');)
        {
            ++text;
        }
        const bool ends = h[0].bare && call_beside(c, in->body, a, false);
        const bool starts = !ends && (h[0].bare || !on_line(c, in, a, false)) &&
                            call_beside(c, in->body, text, true);
        a = b = starts ? text : a;
        h[0] = starts ? (break_half){.at = a, .depth = pa->depth} : h[0];
        h[0].bare = starts || (h[0].bare && !ends);
        h[1].bare = !starts;
    }
    k->level = k->common;
    size_t markers = 0;
    if (caret && h[0].bare && h[1].bare && h[1].depth > 2 && pa->at[h[1].depth - 1].item &&
        item_bare(c, pa->at[h[1].depth - 1].body, &markers))
    {
        return break_list(k, &pa->at[h[1].depth - 2], &pa->at[h[1].depth - 1], a);
    }
    /* The heading, the caption or the item the break parts: one that holds both ends in its own
     * text, or whose text goes whole. A heading's rest stays in the item it stands in. A title or
     * an author is left at an end of its text. */
    const bool own =
        (a_blocks == k->common && b_blocks == k->common) ||
        (blank_past(c, pa, k->common - 1, a, false) && blank_past(c, pb, k->common - 1, b, true));
    const scope *unit = NULL;
    for (const scope *s = &pa->at[k->level - 1]; !marker && k->level > 1; --s)
    {
        const bool left = s->title && ((h[1].bare && blank_between(c, h[1].at, s->close_start)) ||
                                       (h[0].bare && blank_between(c, s->open_end, h[0].at)));
        if (s->kind != SCOPE_INLINE && s->kind != SCOPE_LITERAL && !s->single && !left &&
            !(s->item && own && !unit))
        {
            break;
        }
        unit = s->single || s->item || left ? s : unit;
        --k->level;
    }
    const scope *const caption =
        k->level > 2 && pa->at[k->level - 1].caption ? &pa->at[k->level - 1] : NULL;
    span notes;
    if (caption)
    {
        const scope *const figure = caption - 1;
        size_t past = 0;
        if ((figure->kind != SCOPE_BLOCK && figure->kind != SCOPE_TABLE) ||
            !litryn_general_notes_alone(c, caption->end, figure->close_start, &notes) ||
            (h[0].bare && !h[1].bare && words_start(c, caption->open_end) >= a &&
             object_from(c, caption->open_end, a, &past) == a))
        {
            return LITRYN_OK; /* No paragraph stands between a caption and its picture. */
        }
        if (h[0].bare && !h[1].bare)
        {
            h[0] = (break_half){.at = a, .depth = pa->depth}; /* What shows nothing stays in it. */
        }
        unit = caption;
        k->level -= 2;
    }
    /* A half that shows nothing leaves its heading, its caption or its item whole on the other. */
    const size_t inner = unit ? (size_t)(unit - pa->at) + 1 : 0;
    const bool after =
        unit && h[1].bare && h[1].depth == inner &&
        (!unit->item || litryn_general_notes_alone(c, h[1].at, unit->close_start, &notes));
    if (after || (unit && h[0].bare && h[0].depth == inner && !h[1].bare &&
                  (!unit->item || litryn_general_notes_alone(c, unit->open_end, h[0].at, &notes))))
    {
        /* Of what shows nothing beside the selection a space, a line break or an object stays. */
        const bool alone = !caret && ((h[0].bare && h[0].stays) || (h[1].bare && h[1].stays));
        /* The inline commands round both ends stay with it but for those it loses all text of. */
        size_t ends[2] = {a, b};
        const size_t left[2] = {cut_past(pa, inner, false, &ends[0]),
                                cut_past(pb, inner, true, &ends[1])};
        const size_t gone = left[0] > left[1] ? left[0] : left[1];
        const size_t least = !alone ? inner : gone < k->common ? gone : k->common;
        size_t place = after ? unit->end : unit->start;
        place = after && unit->caption ? unit[-1].end : place;
        k->level = after ? k->level : inner - 1;
        if (caret)
        {
            h[0].at = h[1].at = after ? h[1].at : a; /* Nothing is parted. */
            h[0].depth = h[1].depth = inner;
        }
        for (size_t i = 0; i < 2 && !caret; ++i)
        {
            if (alone || !h[i].bare)
            {
                h[i].at = i ? b : a;
                h[i].depth = cut_past(k->paths[i], least, i != 0, &h[i].at);
            }
        }
        return break_beside(k, unit, place, after, h);
    }
    /* A caret at its paragraph's end parts what follows from it there, one at the start what stands
     * before. */
    if (caret && h[1].bare)
    {
        const bool vacant = h[0].bare && !h[0].held && !h[1].held;
        h[0] = (break_half){
            .kind = vacant ? HALF_MARKER : HALF_TEXT, .at = h[1].at, .depth = h[1].depth};
        half_left(c, pb, k->level, true, false, &h[1]);
    }
    else if (caret && h[0].bare)
    {
        h[1].at = h[0].at;
        h[1].depth = h[0].depth;
        half_left(c, pa, k->level, false, false, &h[0]);
        h[1].depth = h[1].depth == pa->depth ? cut_past(pa, k->level, true, &h[1].at) : h[1].depth;
    }
    else if (caret)
    {
        caret_past(c, pa, k->level, &h[0].at, &h[0].depth);
        h[1].at = h[0].at;
        h[1].depth = h[0].depth;
        line_parted(k, pa, h);
    }
    else
    {
        for (size_t i = 0; i < 2; ++i)
        {
            if (h[i].bare)
            {
                half_left(c, k->paths[i], k->level, i != 0, false, &h[i]);
            }
            else
            {
                h[i].depth = cut_past(k->paths[i], k->level, i != 0, &h[i].at);
            }
        }
    }
    if (h[0].kind == HALF_TEXT)
    {
        /* Text with nothing more on the line after a comment's ends with that comment. */
        size_t comment[2];
        const size_t noted = noted_text(c, h[0].at);
        if (noted && noted < h[0].at && litryn_general_comment_at(c, noted - 1, comment))
        {
            h[0].kind = h[0].depth > k->level ? HALF_NOTES : HALF_TEXT;
            h[0].at = noted;
        }
    }
    const bool starts = caret && h[0].bare && !h[1].bare;
    k->ending_past = caption ? (span){0, 0} : k->ending_past;
    k->lined = k->lined && !caption;
    r = break_between(k, unit, a, b, h, 0);
    if (r == LITRYN_OK && k->ending_past.start < k->ending_past.end)
    {
        const size_t from = k->edits[k->count - 1].end;
        k->edits[k->count++] =
            (planned_edit){from > k->ending_past.start ? from : k->ending_past.start,
                           k->ending_past.end, k->g->bytes.length, 0};
    }
    if (starts && k->count && a >= k->edits[0].end)
    {
        k->caret = a + k->edits[0].length - (k->edits[0].end - k->edits[0].start);
    }
    return r;
}

/* A deletion or typing whose two ends' paragraphs cannot join (literal text taking what it cannot
 * hold, a table) leaves them apart, as Enter does, the typed text at the first's end. */
static litryn_result plan_apart(paragraph_break *k, size_t a, size_t b, const unsigned char *text,
                                size_t length)
{
    const general_context *const c = k->c;
    const scope_path *const pa = k->paths[0];
    litryn_vector *const bytes = &k->g->bytes;
    break_half h[2] = {{.at = a, .depth = pa->depth}, {.at = b, .depth = k->paths[1]->depth}};
    k->level = k->common;
    half_read(c, k->paths[1], true, &h[1]);
    /* Where a block starts a line no paragraph ends, nor between the items of a list. */
    const scope *const s = &k->paths[1]->at[k->paths[1]->depth - 1];
    const part_walk block = litryn_general_part_beside(c, s->body, b, true);
    if (h[1].bare && !holds_items(c, s) &&
        !(block.id != LITRYN_SYNTAX_NONE && block.info.start == b && !on_line(c, s, b, false) &&
          litryn_general_paragraph_stop(c, block.id, &block.info)))
    {
        half_left(c, k->paths[1], k->level, true, true, &h[1]);
    }
    const size_t from = bytes->length;
    litryn_result r = LITRYN_OK;
    if (length)
    {
        r = pa->at[pa->depth - 1].literal
                ? append(bytes, text, length)
                : append_typed(k->g, text, length, c->hides && c->hides[0], true,
                               pa->at[pa->depth - 1].kind == SCOPE_ROW);
    }
    const size_t typed = bytes->length - from;
    r = r == LITRYN_OK ? break_between(k, NULL, a, b, h, typed) : r;
    k->caret = a + typed;
    k->affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    k->kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    return r;
}

/* Deleting [a, b), nothing but blank lines and comments between two paragraphs of one body, makes
 * one paragraph of them that keeps each comment on the line of its own it has (LANGUAGE "Comments
 * and escapes"): of each run of white space beside a comment one line ending stays, with the
 * indentation after it. *taken, whether the range is that. */
static litryn_result plan_noted(const general_context *c, const scope_path *pa,
                                const scope_path *pb, size_t common, size_t a, size_t b,
                                litryn_general_edit *g, bool *planned, bool *taken)
{
    size_t from = a;
    size_t to = b;
    size_t i = pa->depth;
    size_t k = pb->depth;
    for (; i > common && pa->at[i - 1].kind == SCOPE_INLINE &&
           blank_between(c, from, pa->at[i - 1].close_start);
         --i)
    {
        from = pa->at[i - 1].end;
    }
    for (; k > common && pb->at[k - 1].kind == SCOPE_INLINE &&
           blank_between(c, pb->at[k - 1].open_end, to);
         --k)
    {
        to = pb->at[k - 1].start;
    }
    litryn_vector edits = {0};
    litryn_result r = LITRYN_OK;
    bool noted = false;
    bool blank_line = false;
    if (i == common && k == common && from < to)
    {
        r = litryn_vector_init(&edits, c->allocator, sizeof(planned_edit), _Alignof(planned_edit));
    }
    for (size_t at = from; r == LITRYN_OK && i == common && k == common && at < to;)
    {
        size_t comment[2];
        if (litryn_general_comment_at(c, at, comment))
        {
            noted = true;
            at = comment[1];
            continue;
        }
        const size_t end = skip_blank(c, at, to);
        size_t first = SIZE_MAX; /* Past the run's first line ending, and past its last. */
        size_t last = at;
        unsigned char x = 0;
        unsigned char next = 0;
        for (size_t p = at; p < end && byte_at(c, p, &x); ++p)
        {
            if (x == '\n' || x == '\r')
            {
                p += x == '\r' && p + 1 < end && byte_at(c, p + 1, &next) && next == '\n';
                last = p + 1;
                first = first == SIZE_MAX ? last : first;
            }
        }
        if (end == at || first == SIZE_MAX)
        {
            noted = false;
            break; /* Text, or a comment that no line ending parts from what is beside it. */
        }
        if (first < last)
        {
            const planned_edit gone = {first, last, 0, 0};
            blank_line = true;
            r = litryn_vector_push(&edits, &gone, sizeof(gone));
        }
        at = end;
    }
    *taken = r == LITRYN_OK && noted && blank_line;
    if (*taken)
    {
        r = commit_plan(c, edits.data, edits.length, a, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                        LITRYN_AUTHORED_EDIT_POST_TEXT, g, planned);
    }
    litryn_vector_destroy(&edits);
    return r;
}

size_t litryn_general_scopes_common(const scope_path *pa, const scope_path *pb)
{
    size_t common = 0;
    while (common < pa->depth && common < pb->depth && pa->at[common].node == pb->at[common].node)
    {
        ++common;
    }
    for (size_t k = common; k < pa->depth || k < pb->depth; ++k)
    {
        if ((k < pa->depth && pa->at[k].note) || (k < pb->depth && pb->at[k].note))
        {
            return 0;
        }
    }
    return common;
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
    r = r == LITRYN_OK ? litryn_general_path_of(c, b, &pb) : r;
    if (r != LITRYN_OK || pa.overflow || pb.overflow)
    {
        return r;
    }
    size_t past = a;
    r = kind == LITRYN_GENERAL_EDIT_SPLIT && !c->selected ? litryn_general_past_marker(c, a, &past)
                                                          : r;
    const bool marker = a < b && past == b; /* An empty paragraph's caret. */
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (marker)
    {
        pa = pb; /* Not in an unfinished command that ends where it starts. */
    }
    size_t common = litryn_general_scopes_common(&pa, &pb);
    if (!common)
    {
        return r;
    }
    /* A range leaving a `\\verbatim` starts no later than its text's end: the closer's own line
     * stays the closer's. */
    if (common < pa.depth && pa.at[pa.depth - 1].kind == SCOPE_VERBATIM)
    {
        size_t payload = 0;
        size_t payload_end = 0;
        payload_of(c, &pa.at[pa.depth - 1], &payload, &payload_end);
        a = payload_end < a && a <= pa.at[pa.depth - 1].close_start ? payload_end : a;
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
    const bool deletes = kind == LITRYN_GENERAL_EDIT_REPLACE && !length && !apart && a < b;
    size_t free_ends[2] = {0, 0};
    const bool beside =
        deletes && pa.depth == 1 && pb.depth == 1 && free_alone(c, &pa.at[0], a, b, free_ends);
    const bool empties = deletes && !beside && empties_paragraph(c, &pa, &pb, a, b);
    if (deletes && !empties && !(beside && free_ends[0] != pa.at[0].open_end))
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
        return r == LITRYN_OK
                   ? commit_plan(c, &gone, 1, gone.start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                 LITRYN_AUTHORED_EDIT_POST_BLANKLINE, g, planned)
                   : r;
    }
    /* Both ends in one declaration's text, one literal body holding both ends left to its own
     * edits; maths takes no text. */
    if (pa.at[common - 1].kind == SCOPE_ROW || pa.at[common - 1].kind == SCOPE_TABLE ||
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
    if (kind == LITRYN_GENERAL_EDIT_REPLACE && !length && !apart)
    {
        bool taken = false;
        r = plan_noted(c, &pa, &pb, common, a, b, g, planned, &taken);
        if (r != LITRYN_OK || taken)
        {
            return r;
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
    /* Every scope the rewrite closes or opens again has its closer written; Enter's result is read
     * before it is made, which says why it is not. */
    const size_t closed = kind == LITRYN_GENERAL_EDIT_SPLIT ? SIZE_MAX : common;
    for (size_t i = closed; i < pa.depth; ++i)
    {
        if (pa.at[i].close_start == pa.at[i].end)
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = closed; i < pb.depth; ++i)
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
    r = litryn_general_kept_spelling(c, &pa, common, 0, a, text, literal_landing ? length : 0,
                                     &left_spelling, &left_spelled);
    r = r == LITRYN_OK ? litryn_general_kept_spelling(c, &pb, common, b, SIZE_MAX, NULL, 0,
                                                      &right_spelling, &right_spelled)
                       : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The scopes the edit's paragraphs stand in. */
    if (kind == LITRYN_GENERAL_EDIT_SPLIT || apart)
    {
        paragraph_break k = {.c = c,
                             .g = g,
                             .paths = {&pa, &pb},
                             .common = common,
                             .marker = marker,
                             .spelled = {left_spelled, right_spelled},
                             .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                             .planned = planned};
        r = apart ? plan_apart(&k, a, b, text, length) : plan_break(&k, a, b, a_blocks, b_blocks);
        if (r != LITRYN_OK || !k.count)
        {
            return r;
        }
        memcpy(edits, k.edits, sizeof(k.edits));
        count = k.count;
        caret = k.caret;
        affinity = k.affinity;
        post_kind = k.kind;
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
        const bool more = a_inline > a_blocks || keeps || b_inline > b_blocks;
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
                caret = paragraph_right(c, pb.at[pb.depth - 1].close_start, e.end, &unused_right)
                            ? text_end(c, caret)
                            : caret + (text_start(c, on) - e.end);
            }
        }
        unsigned char left_of = 0; /* The blanks a line begins with are none of its text. */
        const size_t margin = line_start(c, start);
        const bool begins =
            margin && byte_at(c, margin - 1, &left_of) && (left_of == '\n' || left_of == '\r');
        const bool kept_start = length || (margin && !begins && left_of != '{');
        affinity =
            kept_start ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        for (size_t i = a_inline; r == LITRYN_OK && i > a_blocks; --i)
        {
            r = litryn_general_close_scope(c, &pa.at[i - 1], i == pa.depth ? left_spelled : NULL, a,
                                           false, bytes);
        }
        r = r == LITRYN_OK ? kept_free(c, start, end, bytes) : r;
        r = r == LITRYN_OK ? append_source(c, bytes, c->kept[0], c->kept[1]) : r;
        if (c->past_kept)
        {
            caret = e.start + (bytes->length - e.offset);
            affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        }
        for (size_t i = b_blocks; r == LITRYN_OK && i < b_inline; ++i)
        {
            r = litryn_general_open_scope(c, &pb.at[i], i + 1 == pb.depth ? right_spelled : NULL,
                                          true, bytes);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        e.length = bytes->length - e.offset;
        const bool vacant = empties && !e.length && !keeps;
        /* The kept start's blocks close after the kept end's paragraph; the kept end's blocks
         * open again before what they keep, or go when they keep nothing. A comment the selection
         * held stays in the block it stands in where that stays, or goes below the paragraph. */
        size_t comment[2];
        bool comments = comment_in(c, pa.at[common - 1].body, start, end, comment);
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
            else if (beside && !e.length)
            {
                /* Beside objects standing free only they stay, with nothing between. */
                const bool first = blank_between(c, holder->open_end, start);
                e.start = free_ends[0] == holder->open_end ? start : free_ends[0];
                e.end = first ? skip_blank(c, end, holder->close_start) : end;
                caret = e.start + (free_ends[1] > e.end ? free_ends[1] - e.end : 0);
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            }
            else if (vacant && holder->kind != SCOPE_INLINE &&
                     !(blank_between(c, holder->open_end, start) &&
                       blank_between(c, end, holder->close_start)))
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
                joined = litryn_general_paragraph_edge(c, inner->body, b, true);
                joined = pa.at[a_blocks - 1].single || pa.at[a_blocks - 1].caption
                             ? litryn_general_before_figure(c, inner->body, b, joined)
                             : joined;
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
            /* The joined paragraph is left with no text. */
            const scope *const holder = &pa.at[a_blocks - 1];
            const bool textual = !inner->literal && !holder->literal;
            const bool bare = !length && !e.length && !keeps && textual &&
                              blank_between(c, e.end, joined) &&
                              blank_between(c, holder->open_end, e.start);
            /* Two items of a list, or two headings, become one, which goes on with what the second
             * one keeps. */
            const scope *const pair[2] = {&pa.at[common], &pb.at[common]};
            const bool one =
                a_blocks > common && b_blocks > common &&
                ((pair[0]->item && pair[1]->item) || (pair[0]->single && pair[1]->single));
            /* The deepest of the kept end's blocks keeping something after the paragraph. One that
             * would keep comments alone goes, and they stand below the joined paragraph; in the one
             * of two they stay, unless it is left empty or others stand below it. */
            size_t keeping = common;
            size_t from = joined;
            for (size_t i = b_blocks; i > common; --i)
            {
                const scope *s = &pb.at[i - 1];
                span notes = {0, 0};
                if (s->literal || (one && i == common + 1 && !comments && !bare)
                        ? !blank_between(c, from, s->close_start)
                        : !litryn_general_notes_alone(c, from, s->close_start, &notes))
                {
                    keeping = i;
                    break;
                }
                comments = comments || notes.start < notes.end;
                from = s->end;
            }
            size_t to = keeping < b_blocks ? pb.at[keeping].end : joined;
            /* Behind the last of the blocks that go, on its line: gone with it from a block that
             * opens again. */
            span behind = {to, to};
            if (keeping < b_blocks && comment_behind(c, to, comment))
            {
                behind.end = comment[1];
            }
            if (keeping > common)
            {
                to = skip_blank(c, behind.end, pb.at[keeping - 1].close_start);
            }
            const size_t kept = common + (one && keeping > common ? 1 : 0);
            for (; kept > common && keeping == kept && to > joined && byte_at(c, to - 1, &trail) &&
                   (trail == ' ' || trail == '\t');
                 --to)
            {
            }
            /* A block that holds nothing but the paragraph left without text keeps its braces
             * empty. */
            const bool empty_body =
                bare && (!comments || a_blocks > kept) && (a_blocks == 1 || holder->line) &&
                (a_blocks > kept ||
                 (keeping == common && blank_between(c, to, holder->close_start)));
            const bool empty_line = vacant && textual && !empty_body;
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
            else if (!length && !e.length && !comments && textual &&
                     (holder->single || holder->caption) && blank_between(c, e.end, joined))
            {
                /* It takes no `\\blankline`: the caret is on the line below its comments. */
                const size_t noted =
                    litryn_general_noted_line(c, holder, e.start, holder->close_start);
                caret = noted != SIZE_MAX ? noted : caret;
                affinity = noted != SIZE_MAX ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : affinity;
                post_kind =
                    noted != SIZE_MAX ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START : post_kind;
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
            r = r == LITRYN_OK && empty_line ? atom(g, "\\blankline") : r;
            e.length = bytes->length - e.offset;
            const size_t at_offset = bytes->length;
            const bool nothing = !e.length && blank_between(c, moved, joined);
            g->begins =
                begins && nothing && e.start == start && joined == e.end ? at_offset + 1 : 0;
            /* The comments of a block that goes follow its words into the one that takes them,
             * below its own, or below that where it is left with none. */
            const scope *const below = &pa.at[kept - 1];
            const bool takes = a_blocks > kept && !bare && takes_notes(c, holder);
            const span parts[2] = {
                {keeping < b_blocks ? pb.at[keeping].start : end, end},
                {joined, keeping < b_blocks ? pb.at[keeping].close_start : joined}};
            span indent = litryn_general_level_indent(c, &pa, a_blocks, a);
            size_t gone = start; /* Past what of the comments that go is written. */
            if (r == LITRYN_OK && takes)
            {
                gone = holder->close_start < end ? holder->close_start : end;
                r = write_notes(c, g, holder, start, gone, &indent, NOTES_BELOW);
            }
            for (size_t i = 0; r == LITRYN_OK && takes && i < 2; ++i)
            {
                r = write_notes(c, g, holder, parts[i].start, parts[i].end, &indent, NOTES_BELOW);
            }
            r = r == LITRYN_OK
                    ? close_blocks(c, g, &pa, a_blocks, kept, a, nothing, bare, &gone, end)
                    : r;
            /* What follows the joined paragraph where it is stays as it is written. */
            const bool follows = kept > common && !comments && a_blocks == kept && b_blocks == kept;
            indent = litryn_general_level_indent(c, &pa, kept, a);
            r = r == LITRYN_OK
                    ? write_notes(c, g, below, gone, kept < b_blocks ? pb.at[kept].start : end,
                                  &indent, gone != start ? NOTES_BEHIND : NOTES_BELOW)
                    : r;
            for (size_t i = 0; r == LITRYN_OK && !takes && i < 2; ++i)
            {
                r = write_notes(c, g, below, parts[i].start, parts[i].end, &indent, NOTES_BELOW);
            }
            if (keeping > common || (bytes->length > at_offset && ends_noted(g)))
            {
                r = r == LITRYN_OK
                        ? write_notes(c, g, below, behind.start, behind.end, &indent, NOTES_BELOW)
                        : r;
                to = keeping > common ? to : to < behind.end ? behind.end : to;
            }
            unsigned char after = 0;
            if (r == LITRYN_OK && bytes->length > at_offset && ends_noted(g) && keeping == common)
            {
                /* Blanks its line ends with would stand behind the comment. */
                for (lined = to; byte_at(c, lined, &after) && (after == ' ' || after == '\t');
                     ++lined)
                {
                }
                const bool ended = !byte_at(c, lined, &after) || after == '\n' || after == '\r';
                to = ended ? lined : to;
                r = ended ? LITRYN_OK : append(bytes, le, le_length);
            }
            for (int k = 0; r == LITRYN_OK && keeping > common && !follows && k < 2; ++k)
            {
                r = append(bytes, le, le_length);
            }
            for (size_t i = kept; r == LITRYN_OK && i < keeping; ++i)
            {
                const scope *const s = &pb.at[i];
                bool held = false;
                r = open_noted(c, g, s, i + 1 < b_blocks ? pb.at[i + 1].start : end,
                               litryn_general_level_indent(c, &pb, i + 1, b), &held);
                r = r == LITRYN_OK && !held ? litryn_general_open_scope(c, s, NULL, true, bytes)
                                            : r;
                if (r == LITRYN_OK && !held && i + 1 == keeping &&
                    opener_line(c, s) == s->open_end && litryn_general_comment_at(c, to, comment))
                {
                    r = append(bytes, le, le_length); /* The comment it begins with has a line. */
                    to = line_start(c, to);
                }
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
    return commit_plan(c, edits, count, caret, affinity, post_kind, g, planned);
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
                               .hides = shown ? shown->hides : NULL,
                               .kept = {shown ? shown->kept[0] : 0, shown ? shown->kept[1] : 0},
                               .past_kept = shown && shown->past_kept,
                               .selected = shown && shown->selected,
                               .from_before = shown && shown->from_before};
    bool planned = false;
    if (r == LITRYN_OK)
    {
        g->ending = endings[ending];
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

/* How many of the scopes of `path` the item is in that its place stands in, with the item itself:
 * 0 for none. */
static size_t item_level(const scope_path *path)
{
    size_t level = path->overflow ? 0 : path->depth;
    while (level && !path->at[level - 1].item)
    {
        --level;
    }
    return level > 2 ? level : 0;
}

/* Whether nothing shows before the place `at` of `path` in its item: it starts the item's words,
 * out of the inline commands and the paragraph's own blocks round them. An empty paragraph before
 * more that the item holds is a paragraph of its own. */
static bool starts_item(const general_context *c, const scope_path *path, size_t at)
{
    for (size_t i = path->depth; i > 0; --i)
    {
        const scope *const s = &path->at[i - 1];
        const size_t words = words_start(c, s->open_end);
        size_t past = words;
        size_t markers = 0;
        if (litryn_general_past_marker(c, words, &past) != LITRYN_OK || past < at ||
            (past > words && !item_bare(c, s->body, &markers)))
        {
            return false;
        }
        if (s->item)
        {
            return true;
        }
        if (s->kind != SCOPE_INLINE && s->kind != SCOPE_LITERAL && s->kind != SCOPE_VERBATIM &&
            !s->flow)
        {
            return false;
        }
        at = s->start;
    }
    return false;
}

/* A list that items leave, the first and the last of them each at a place in it. */
typedef struct left_list
{
    size_t node, first, last;
} left_list;

/* items_leave for the items of one list, planned with others: the caret is that of the first. */
static litryn_result list_leaves(paragraph_break *k, const left_list *left, litryn_vector *edits)
{
    scope_path path;
    scope_path end;
    litryn_result r = litryn_general_path_of(k->c, left->first, &path);
    r = r == LITRYN_OK ? litryn_general_path_of(k->c, left->last, &end) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const size_t level = item_level(&path);
    k->paths[0] = &path;
    return items_leave(k, &path.at[level - 2], &path.at[level - 1], &end.at[item_level(&end) - 1],
                       left->first, edits);
}

static int by_place(const void *a, const void *b)
{
    const planned_edit *const x = a;
    const planned_edit *const y = b;
    return x->start != y->start ? (x->start > y->start) - (x->start < y->start)
                                : (x->end > y->end) - (x->end < y->end);
}

litryn_result litryn_general_edit_leave_plan(litryn_allocator allocator,
                                             const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, const size_t *places,
                                             size_t count, bool starts,
                                             litryn_authored_edit_line_ending ending,
                                             litryn_general_edit **out)
{
    if (!out || !source || !syntax || !places || !count || ending > LITRYN_AUTHORED_EDIT_LINE_CR ||
        places[count - 1] > litryn_source_length(source))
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
    litryn_vector edits = {0};
    litryn_result r = create(allocator, source, revision, &g);
    r = r == LITRYN_OK
            ? litryn_vector_init(&edits, allocator, sizeof(planned_edit), _Alignof(planned_edit))
            : r;
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    paragraph_break k = {.c = &c, .g = g, .undone = !starts};
    /* The lists round a place, each after the one it is in. */
    left_list open[GENERAL_DEPTH];
    size_t depth = 0;
    bool planned = true;
    if (r == LITRYN_OK)
    {
        g->ending = endings[ending];
    }
    for (size_t i = 0; r == LITRYN_OK && planned && i <= count; ++i)
    {
        scope_path path = {.depth = 0};
        r = i < count ? litryn_general_path_of(&c, places[i], &path) : r;
        const size_t level = r == LITRYN_OK ? item_level(&path) : 0;
        const size_t list = level ? path.at[level - 2].node : LITRYN_SYNTAX_NONE;
        planned = i == count || (level && (!starts || starts_item(&c, &path, places[i])));
        for (bool within = false; r == LITRYN_OK && planned && depth && !within; depth -= !within)
        {
            for (size_t s = 0; s < path.depth && !within; ++s)
            {
                within = path.at[s].node == open[depth - 1].node;
            }
            r = within ? r : list_leaves(&k, &open[depth - 1], &edits);
        }
        if (i < count && planned && depth && open[depth - 1].node == list)
        {
            open[depth - 1].last = places[i];
        }
        else if (i < count && planned)
        {
            open[depth++] = (left_list){list, places[i], places[i]};
        }
    }
    if (r == LITRYN_OK && planned)
    {
        qsort(edits.data, edits.length, sizeof(planned_edit), by_place);
        r = commit_plan(&c, edits.data, edits.length, k.caret, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        k.kind, g, &planned);
    }
    litryn_vector_destroy(&edits);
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
    litryn_result r = litryn_general_path_of(c, a, &out->pa);
    r = r == LITRYN_OK ? litryn_general_path_of(c, b, &out->pb) : r;
    if (r != LITRYN_OK || out->pa.overflow || out->pb.overflow)
    {
        return r;
    }
    out->common = litryn_general_scopes_common(&out->pa, &out->pb);
    if (!out->common)
    {
        return r;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const scope_path *path = k ? &out->pb : &out->pa;
        for (size_t i = 0; i < path->depth; ++i)
        {
            /* Literal text and maths take no other source. */
            if (path->at[i].literal || path->at[i].close_start == path->at[i].end)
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
        r = r == LITRYN_OK ? litryn_general_close_scope(c, &pa->at[i - 1], NULL, a, false, bytes)
                           : r;
    }
    span indent = litryn_general_level_indent(c, pa, level, a);
    r = r == LITRYN_OK ? write_notes(c, g, &pa->at[level - 1], e.start, e.end, &indent, NOTES_BELOW)
                       : r;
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
            r = r == LITRYN_OK && i < pb->depth
                    ? litryn_general_reopen_scope(c, &pb->at[i], b, bytes)
                    : r;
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
    return commit_plan(c, &e, 1, e.start + caret - e.offset, affinity, post_kind, g, planned);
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
