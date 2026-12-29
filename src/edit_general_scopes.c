#include "edit_general_internal.h"

#include "command_names.h"
#include "litryn/source.h"

#include <string.h>

/* With just one child, a qualified name spans the plain name itself. */
static size_t plain_name(const general_context *c, const litryn_syntax_node_info *info,
                         char name[GENERAL_NAME])
{
    return info->child_count == 1 && info->length <= GENERAL_NAME &&
                   read_bytes(c, info->start, info->length, name) == LITRYN_OK
               ? info->length
               : 0;
}

size_t litryn_general_command_name(const general_context *c, size_t id, char name[GENERAL_NAME])
{
    size_t next;
    for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE; child = next)
    {
        litryn_syntax_node_info info;
        if (node_with_next(c, child, &info, &next) != LITRYN_OK)
        {
            return 0;
        }
        if (info.kind == LITRYN_SYNTAX_QUALIFIED_NAME)
        {
            return plain_name(c, &info, name);
        }
    }
    return 0;
}

static const char *const inline_names[] = {"format", "color", "nobreak", "link",
                                           "strong", "emph",  "strike",  "underline"};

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
    litryn_syntax_node_info whole = *info;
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
        if (literal)
        {
            body = open;
            whole = part;
        }
    }
    else
    {
        if (info->kind != LITRYN_SYNTAX_CONSTRUCT)
        {
            return false;
        }
        char name[GENERAL_NAME];
        size_t n = 0;
        size_t next;
        for (size_t child = litryn_syntax_first_of(id, info->child_count);
             child != LITRYN_SYNTAX_NONE; child = next)
        {
            litryn_syntax_node_info part;
            if (node_with_next(c, child, &part, &next) != LITRYN_OK)
            {
                return false;
            }
            if (part.kind == LITRYN_SYNTAX_QUALIFIED_NAME)
            {
                n = plain_name(c, &part, name);
            }
            if (part.kind == LITRYN_SYNTAX_CONTENT || part.kind == LITRYN_SYNTAX_LITERAL)
            {
                body = child;
                whole = part;
                literal = part.kind == LITRYN_SYNTAX_LITERAL;
                break;
            }
        }
        if (body == LITRYN_SYNTAX_NONE)
        {
            return false;
        }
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
    open = wrapper && !literal ? open : litryn_syntax_first_of(body, whole.child_count);
    const size_t close = last_child(c, body);
    litryn_syntax_node_info opened;
    litryn_syntax_node_info closed;
    if (open == LITRYN_SYNTAX_NONE || node(c, open, &opened) != LITRYN_OK ||
        opened.kind != LITRYN_SYNTAX_TOKEN || close == open || node(c, close, &closed) != LITRYN_OK)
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
            read_bytes(c, label.start, label.length, name) != LITRYN_OK ||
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
    size_t next;
    for (size_t child = child_reaching(c, id, at); child != LITRYN_SYNTAX_NONE; child = next)
    {
        litryn_syntax_node_info info;
        litryn_result r = node_with_next(c, child, &info, &next);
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
        if (at < info.start + info.length)
        {
            break; /* The next sibling begins past this place. */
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

bool litryn_general_holds_parts(const general_context *c, const scope *s)
{
    char name[GENERAL_NAME];
    const size_t length = litryn_general_command_name(c, s->node, name);
    return litryn_command_holds_parts((const unsigned char *)name, length);
}

bool litryn_general_comment_in(const general_context *c, size_t id, size_t from, size_t to,
                               size_t comment[2])
{
    if (from >= to)
    {
        return false;
    }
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
            litryn_general_comment_in(c, child, from, to, comment))
        {
            return true;
        }
    }
    return false;
}

bool litryn_general_comment_behind(const general_context *c, size_t at, size_t comment[2])
{
    unsigned char x = 0;
    while (byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    return x == '-' && litryn_general_comment_at(c, at, comment) && comment[0] == at;
}

void litryn_general_notes_held(litryn_general_edit *g, size_t start)
{
    g->comment_start = g->comment_start < g->comment_end ? g->comment_start : start;
    g->comment_end = g->bytes.length;
}

bool litryn_general_ends_noted(const litryn_general_edit *g)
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
    const size_t depth =
        litryn_general_path_of(c, at, &path) == LITRYN_OK ? paragraph_scopes(&path, path.depth) : 0;
    if (!depth || path.at[depth - 1].node != in->node || line <= in->open_end ||
        !byte_at(c, line - 1, &x) || (x != '\n' && x != '\r'))
    {
        return false;
    }
    *out = (span){line, at};
    return true;
}

litryn_result litryn_general_write_notes(const general_context *c, litryn_general_edit *g,
                                         const scope *in, size_t from, size_t to, span *indent,
                                         notes_place place)
{
    litryn_vector *const bytes = &g->bytes;
    const size_t start = bytes->length;
    const bool text = !litryn_general_holds_parts(c, in);
    size_t comment[2];
    litryn_result r = LITRYN_OK;
    if (place == NOTES_BEHIND && litryn_general_comment_behind(c, from, comment) &&
        comment[1] <= to)
    {
        r = append_source(c, bytes, from, comment[1]);
        from = comment[1];
    }
    for (; r == LITRYN_OK && from < to && litryn_general_comment_in(c, 0, from, to, comment);
         from = comment[1])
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
        litryn_general_notes_held(g, start);
    }
    return r;
}

void litryn_general_payload(const general_context *c, const scope *s, size_t *from, size_t *to)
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
    litryn_general_payload(c, &s, &from, &to);
    child->start = from;
    child->length = to - from;
    return true;
}

size_t litryn_general_opener_line(const general_context *c, const scope *s)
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

litryn_result litryn_general_reopen_heading(const general_context *c, const scope *s, bool line,
                                            litryn_vector *out)
{
    const litryn_result r = heading_header(c, s->node, out);
    return r == LITRYN_OK && line
               ? append_source(c, out, s->open_end, litryn_general_opener_line(c, s))
               : r;
}

litryn_result litryn_general_reopen_scope(const general_context *c, const scope *s, size_t at,
                                          litryn_vector *out)
{
    if (s->kind != SCOPE_VERBATIM)
    {
        return litryn_general_open_scope(c, s, NULL, true, out);
    }
    litryn_result r = append_source(c, out, s->start, s->open_end);
    size_t payload = 0;
    size_t unused = 0;
    litryn_general_payload(c, s, &payload, &unused);
    if (r != LITRYN_OK || payload == s->open_end)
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

bool litryn_general_free_within(const general_context *c, size_t from, size_t to)
{
    const litryn_authored_origin *const free = c->free ? c->free->data : NULL;
    bool within = false;
    for (size_t i = 0; free && !within && i < c->free->length; ++i)
    {
        within = from <= free[i].start && free[i].start + free[i].length <= to;
    }
    return within;
}

litryn_result litryn_general_kept_free(const general_context *c, size_t from, size_t to,
                                       litryn_vector *out)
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

size_t litryn_general_blank_start(const general_context *c, size_t at)
{
    unsigned char x = 0;
    while (at && byte_at(c, at - 1, &x) && blank(x))
    {
        --at;
    }
    return at;
}

size_t litryn_general_blank_end(const general_context *c, size_t at)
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

size_t litryn_general_lines_past(const general_context *c, size_t edge, bool after, size_t *at)
{
    size_t lines = 0;
    unsigned char last = 0;
    for (unsigned char x = 0; *at != edge && byte_at(c, after ? *at : *at - 1, &x) && blank(x);
         last = x)
    {
        const bool pair = after ? last == '\r' && x == '\n' : last == '\n' && x == '\r';
        lines += (x == '\n' || x == '\r') && !pair;
        *at = after ? *at + 1 : *at - 1;
    }
    return lines;
}

bool litryn_general_is_list(const general_context *c, const scope *s)
{
    static const char *const names[] = {"list"};
    char name[GENERAL_NAME];
    return name_is(name, litryn_general_command_name(c, s->node, name), names, 1);
}

bool litryn_general_header_same(const general_context *c, const scope *a, const scope *b)
{
    bool same = a->open_end - a->start == b->open_end - b->start;
    unsigned char x = 0;
    unsigned char y = 0;
    for (size_t i = 0; same && i < a->open_end - a->start; ++i)
    {
        same = byte_at(c, a->start + i, &x) && byte_at(c, b->start + i, &y) && x == y;
    }
    return same;
}

bool litryn_general_list_beside(const general_context *c, size_t body, size_t at, bool after,
                                scope *out)
{
    part_walk w = litryn_general_part_beside(c, body, at, after);
    while (w.id != LITRYN_SYNTAX_NONE &&
           (w.info.kind == LITRYN_SYNTAX_BLANK_LINE || w.info.kind == LITRYN_SYNTAX_SOFT_NEWLINE ||
            w.info.kind == LITRYN_SYNTAX_TRIVIA))
    {
        litryn_general_part_next(c, &w);
    }
    return w.id != LITRYN_SYNTAX_NONE && litryn_general_scope_of(c, w.id, &w.info, out) &&
           litryn_general_is_list(c, out) &&
           (after ? blank_between(c, at, out->start) : blank_between(c, out->end, at));
}

bool litryn_general_is_marker(const general_context *c, size_t id,
                              const litryn_syntax_node_info *info)
{
    static const char *const marker[] = {"blankline"};
    char name[GENERAL_NAME];
    return info->kind == LITRYN_SYNTAX_CONSTRUCT &&
           name_is(name, litryn_general_command_name(c, id, name), marker, 1);
}

bool litryn_general_part_bare(const general_context *c, size_t id,
                              const litryn_syntax_node_info *info, size_t from, size_t to,
                              bool unit)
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
        bare =
            node(c, child, &part) == LITRYN_OK &&
            (part.kind == LITRYN_SYNTAX_TOKEN ||
             litryn_general_part_bare(c, child, &part, part.start, part.start + part.length, unit));
    }
    return bare;
}

size_t litryn_general_noted_end(const general_context *c, size_t at, size_t limit)
{
    size_t comment[2];
    at = litryn_general_blank_end(c, at);
    while (at < limit && litryn_general_comment_at(c, at, comment))
    {
        at = litryn_general_blank_end(c, comment[1]);
    }
    return at < limit ? at : limit;
}

bool litryn_general_notes_alone(const general_context *c, size_t from, size_t to, span *notes)
{
    size_t comment[2];
    *notes = (span){to, to};
    if (litryn_general_noted_end(c, from, to) != to)
    {
        return false;
    }
    const size_t last = litryn_general_blank_start(c, to);
    if (last > from && litryn_general_comment_at(c, last - 1, comment))
    {
        notes->start = litryn_general_blank_end(c, from);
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

size_t litryn_general_noted_start(const general_context *c, size_t at, size_t limit)
{
    size_t comment[2];
    at = litryn_general_blank_start(c, at);
    while (at > limit && litryn_general_comment_at(c, at - 1, comment))
    {
        at = litryn_general_blank_start(c, comment[0]);
    }
    return at > limit ? at : limit;
}

bool litryn_general_paragraph_left(const general_context *c, size_t open, size_t at, size_t *left)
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

size_t litryn_general_text_end(const general_context *c, size_t at)
{
    size_t comment[2];
    size_t end = litryn_general_blank_start(c, at);
    while (end && litryn_general_comment_at(c, end - 1, comment))
    {
        at = end = litryn_general_blank_start(c, comment[0]);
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

size_t litryn_general_text_start(const general_context *c, size_t at)
{
    size_t comment[2];
    size_t start = litryn_general_blank_end(c, at);
    while (litryn_general_comment_at(c, start, comment))
    {
        at = start = litryn_general_blank_end(c, comment[1]);
    }
    return at;
}

bool litryn_general_text_follows(const general_context *c, const scope_path *path, size_t at)
{
    size_t i = path->depth;
    size_t unused;
    for (; i > 1 && path->at[i - 1].kind == SCOPE_INLINE &&
           blank_between(c, at, path->at[i - 1].close_start);
         --i)
    {
        at = path->at[i - 1].end;
    }
    /* A bare cell's text ends at the `|` after it. */
    const bool cell = i && path->at[i - 1].kind == SCOPE_ROW &&
                      child_at(c, path->at[i - 1].body,
                               litryn_general_blank_end(c, litryn_general_text_start(c, at)),
                               LITRYN_SYNTAX_CELL_SEPARATOR) != LITRYN_SYNTAX_NONE;
    return i && !cell &&
           !litryn_general_paragraph_right(c, path->at[i - 1].close_start, at, &unused);
}

size_t litryn_general_line_below(const general_context *c, const scope_path *path, size_t level,
                                 size_t at)
{
    const size_t end = litryn_general_paragraph_edge(c, path->at[level - 1].body, at, true);
    for (size_t i = path->depth; i >= level; --i)
    {
        const scope *const s = &path->at[i - 1];
        for (part_walk w = litryn_general_part_beside(c, s->body, at, true);
             w.id != LITRYN_SYNTAX_NONE && w.info.start < s->close_start && w.info.start < end;
             litryn_general_part_next(c, &w))
        {
            if (w.info.kind == LITRYN_SYNTAX_SOFT_NEWLINE && w.info.start >= at)
            {
                return w.info.start;
            }
        }
        at = s->end;
    }
    return end;
}

size_t litryn_general_ending_start(const general_context *c, size_t line)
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

void litryn_general_blank_line(const general_context *c, size_t close, bool written, size_t *a,
                               size_t *b)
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
    const size_t own = left;
    const size_t line = right;
    left = litryn_general_ending_start(c, left);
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
        *a = note ? own : *a; /* The comment keeps its indentation. */
        *b = right;
    }
    else if (!goes_on && follows && (next == close || note))
    {
        *a = above;
        *b = line;
    }
}

bool litryn_general_brace_written(const scope_path *path, size_t common, size_t at, bool after)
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

size_t litryn_general_closer_line(const general_context *c, const scope *s)
{
    const size_t line = line_start(c, s->close_start);
    const size_t ending = line > s->open_end ? litryn_general_ending_start(c, line) : line;
    const bool own = (s->kind == SCOPE_BLOCK || s->kind == SCOPE_VERBATIM) && ending < line;
    return own ? ending : s->close_start;
}

size_t litryn_general_closer_from(const general_context *c, const scope *s, size_t kept, bool next)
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
    return line && !ended ? litryn_general_closer_line(c, s) : s->close_start;
}

litryn_result litryn_general_close_scope(const general_context *c, const scope *s,
                                         const respelling *spelled, size_t kept, bool next,
                                         litryn_vector *out)
{
    if (spelled)
    {
        litryn_result r = LITRYN_OK;
        if (s->kind == SCOPE_VERBATIM)
        {
            size_t from;
            size_t to;
            litryn_general_payload(c, s, &from, &to);
            const char *const line = spelled->add_close;
            r = line ? append(out, line, strlen(line)) : append_source(c, out, to, s->close_start);
        }
        return r == LITRYN_OK ? litryn_general_literal_delimiter(out, ']', spelled->level) : r;
    }
    const size_t from = litryn_general_closer_from(c, s, kept, next);
    const size_t line = line_start(c, kept);
    const bool empty = next && s->kind == SCOPE_VERBATIM && from == s->close_start;
    const litryn_result r = empty && line > s->open_end
                                ? append_source(c, out, litryn_general_ending_start(c, line), line)
                                : LITRYN_OK;
    return r == LITRYN_OK ? append_source(c, out, from, s->end) : r;
}

litryn_result litryn_general_open_scope(const general_context *c, const scope *s,
                                        const respelling *spelled, bool line, litryn_vector *out)
{
    /* A `\\verb` keeps the line ending its opener has, without which the one before its closer
     * would be text. */
    size_t from = s->open_end;
    size_t to = s->open_end;
    if (s->kind == SCOPE_LITERAL)
    {
        litryn_general_payload(c, s, &from, &to);
    }
    const size_t end = spelled                            ? spelled->open
                       : line && s->kind != SCOPE_LITERAL ? litryn_general_opener_line(c, s)
                                                          : from;
    litryn_result r = append_source(c, out, s->start, end);
    r = r == LITRYN_OK && spelled ? litryn_general_literal_delimiter(out, '[', spelled->level) : r;
    return r == LITRYN_OK && spelled ? append_source(c, out, s->open_end, from) : r;
}

litryn_result litryn_general_close_noted(const general_context *c, litryn_general_edit *g,
                                         const scope *s, span outer, size_t kept, bool next)
{
    if (!litryn_general_ends_noted(g))
    {
        return litryn_general_close_scope(c, s, NULL, kept, next, &g->bytes);
    }
    const size_t line = litryn_general_closer_line(c, s);
    litryn_result r = LITRYN_OK;
    if (line == s->close_start)
    {
        r = append(&g->bytes, g->ending, strlen(g->ending));
        r = r == LITRYN_OK ? append_source(c, &g->bytes, outer.start, outer.end) : r;
    }
    return r == LITRYN_OK ? append_source(c, &g->bytes, line, s->end) : r;
}

bool litryn_general_takes_notes(const general_context *c, const scope *s)
{
    return !s->literal && litryn_general_closer_line(c, s) < s->close_start;
}

litryn_result litryn_general_close_blocks(const general_context *c, litryn_general_edit *g,
                                          const scope_path *path, size_t depth, size_t level,
                                          size_t kept, bool next, bool empty, size_t *from,
                                          size_t to, const respelling *spelled)
{
    const size_t start = *from;
    litryn_result r = LITRYN_OK;
    for (size_t i = depth; r == LITRYN_OK && i > level; --i)
    {
        const scope *const s = &path->at[i - 1];
        const bool first = i == depth;
        const bool takes = !first || (!empty && litryn_general_takes_notes(c, s));
        const size_t end = s->close_start < to ? s->close_start : to;
        span indent = litryn_general_level_indent(c, path, i, kept);
        size_t comment[2];
        r = takes
                ? litryn_general_write_notes(c, g, s, *from, end, &indent,
                                             !first && *from != start ? NOTES_BEHIND : NOTES_BELOW)
                : r;
        r = r != LITRYN_OK ? r
            : first && spelled && s->kind == SCOPE_VERBATIM
                ? litryn_general_close_scope(c, s, spelled, kept, next, &g->bytes)
                : litryn_general_close_noted(c, g, s,
                                             litryn_general_level_indent(c, path, i - 1, s->start),
                                             first && empty ? s->open_end : kept, next && first);
        *from = !takes && litryn_general_comment_in(c, 0, *from, end, comment) ? *from : s->end;
    }
    return r;
}

litryn_result litryn_general_open_noted(const general_context *c, litryn_general_edit *g,
                                        const scope *s, size_t to, span indent, bool *held)
{
    size_t comment[2];
    *held = litryn_general_comment_in(c, 0, s->open_end, to, comment);
    if (!*held)
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_general_open_scope(c, s, NULL, false, &g->bytes);
    r = r == LITRYN_OK ? litryn_general_write_notes(c, g, s, s->open_end, to, &indent, NOTES_BEHIND)
                       : r;
    r = r == LITRYN_OK ? append(&g->bytes, g->ending, strlen(g->ending)) : r;
    return r == LITRYN_OK ? append_source(c, &g->bytes, indent.start, indent.end) : r;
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
