#include "edit_general_internal.h"

#include "authored_plan.h"
#include "edit_fragment.h"
#include "listing_indent.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "source_edits.h"

#include <string.h>

/* Typed text appended as typing writes it (litryn_authored_edit_encode_typed). */
litryn_result litryn_general_encode_typed(litryn_vector *bytes, const void *text, size_t length,
                                          bool left, bool right, bool pipe)
{
    size_t width = 0;
    if (!litryn_authored_edit_encode_typed(NULL, &width, text, length, left, right, pipe) ||
        width > SIZE_MAX - bytes->length)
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

litryn_result litryn_general_written(litryn_general_edit *g, size_t from, size_t to)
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
        const size_t width = litryn_edit_written_atom(bytes + i, to - i);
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

litryn_result litryn_general_atom(litryn_general_edit *g, const char *name)
{
    const size_t from = g->bytes.length;
    litryn_result r = append(&g->bytes, name, strlen(name));
    r = r == LITRYN_OK ? append(&g->bytes, LITRYN_EDIT_NAME_END, sizeof(LITRYN_EDIT_NAME_END) - 1)
                       : r;
    return r == LITRYN_OK ? litryn_general_written(g, from, g->bytes.length) : r;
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

litryn_result litryn_general_append_lines(litryn_vector *out, const unsigned char *text,
                                          size_t length, const char *ending)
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

litryn_result litryn_general_append_pasted(litryn_general_edit *g, const unsigned char *text,
                                           size_t length, bool left, bool right, bool pipe)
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
    r = r == LITRYN_OK && lead
            ? litryn_general_encode_typed(&g->bytes, text, lead, left, false, false)
            : r;
    const size_t *cell = cells.data;
    size_t at = 0;
    for (size_t i = 0; r == LITRYN_OK && i < cells.length; ++i)
    {
        r = litryn_general_append_lines(&g->bytes, own + at, cell[i] - at, g->ending);
        r = r == LITRYN_OK ? append(&g->bytes, "\\", 1) : r;
        at = cell[i];
    }
    r = r == LITRYN_OK ? litryn_general_append_lines(&g->bytes, own + at, size - at, g->ending) : r;
    if (r == LITRYN_OK && litryn_fragment_ends_bare(own, size))
    {
        const size_t name = g->bytes.length;
        r = litryn_vector_push(&g->atoms, &name, sizeof(name));
        r = r == LITRYN_OK
                ? append(&g->bytes, LITRYN_EDIT_NAME_END, sizeof(LITRYN_EDIT_NAME_END) - 1)
                : r;
    }
    r = r == LITRYN_OK && tail
            ? litryn_general_encode_typed(&g->bytes, own + size, tail, false, right, false)
            : r;
    litryn_vector_destroy(&cells);
    return r;
}

litryn_result litryn_general_append_typed(litryn_general_edit *g, const void *text, size_t length,
                                          bool left, bool right, bool pipe)
{
    if (g->pasted)
    {
        return litryn_general_append_pasted(g, text, length, left, right, pipe);
    }
    const size_t from = g->bytes.length;
    const litryn_result r = litryn_general_encode_typed(&g->bytes, text, length, left, right, pipe);
    return r == LITRYN_OK ? litryn_general_written(g, from, g->bytes.length) : r;
}

void litryn_general_move_atoms(litryn_general_edit *g, size_t from, size_t to, size_t delta)
{
    size_t *at = g->atoms.data;
    for (size_t i = 0; i < g->atoms.length; ++i)
    {
        at[i] += at[i] >= from && at[i] < to ? delta : 0;
    }
}

bool litryn_general_bare_command_before(const general_context *c, size_t at, bool *dotted)
{
    /* The longest name, a dot, its introducing backslash and the byte before it fit here.
     * A longer run of backslashes is read only when there is a name. */
    unsigned char look[67];
    const size_t count = at < sizeof(look) ? at : sizeof(look);
    if (!count || read_bytes(c, at - count, count, look) != LITRYN_OK)
    {
        return false;
    }
    const bool dot = dotted && look[count - 1] == '.';
    const size_t end = count - dot;
    size_t from = end;
    unsigned char b = 0;
    while (from)
    {
        b = look[from - 1];
        if (((b | 32) < 'a' || (b | 32) > 'z') && (b < '0' || b > '9') && b != '-')
        {
            break;
        }
        --from;
    }
    if (!from || from == end || end - from > 64 || look[from - 1] != '\\' ||
        (look[from] | 32) < 'a' || (look[from] | 32) > 'z')
    {
        return false;
    }
    const size_t k = at - count + from;
    size_t slashes = 0;
    if (dotted)
    {
        *dotted = dot;
    }
    while (slashes < from && look[from - 1 - slashes] == '\\')
    {
        ++slashes;
    }
    while (slashes >= from && k > slashes && byte_at(c, k - 1 - slashes, &b) && b == '\\')
    {
        ++slashes;
    }
    return slashes % 2 == 1;
}

bool litryn_general_literal_fits(const general_context *c, const scope *s,
                                 const unsigned char *text, size_t length)
{
    unsigned char opener = 0;
    const bool brace = byte_at(c, s->open_end - 1, &opener) && opener == '{';
    const bool verb = s->kind == SCOPE_LITERAL;
    for (size_t i = 0; i < length; ++i)
    {
        if (text[i] == '\r' || (text[i] == '\n' && (s->maths || (!verb && i + 1 == length))) ||
            (!verb && (brace ? text[i] == '{' || text[i] == '}' : text[i] == ']')))
        {
            return false;
        }
    }
    return true;
}

bool litryn_general_ending_taken(const general_context *c, const scope *s,
                                 const unsigned char *text, size_t length, bool closed)
{
    size_t from = 0;
    size_t to = 0;
    litryn_general_payload(c, s, &from, &to);
    return length && text[length - 1] == '\n' && from > s->open_end &&
           (closed || to == s->close_start);
}

static litryn_result push_byte(litryn_vector *out, unsigned char byte)
{
    return append(out, &byte, 1);
}

/* A literal group's closer anywhere in its payload, including one that
 * borrows the closing delimiter's first `]`. */
static bool literal_closes(const unsigned char *payload, size_t length, size_t level,
                           bool separate_closer)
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
        if (equals == level && (k == length ? !separate_closer : payload[k] == ']'))
        {
            return true;
        }
    }
    return false;
}

/* Whether each brace of the text has its partner in it, so that braces hold it. */
static bool braces_hold(const unsigned char *text, size_t length)
{
    size_t depth = 0;
    for (size_t i = 0; i < length; ++i)
    {
        if (text[i] == '}' && !depth)
        {
            return false;
        }
        depth += text[i] == '{';
        depth -= text[i] == '}';
    }
    return !depth;
}

size_t litryn_literal_level(const unsigned char *text, size_t length, size_t level,
                            bool separate_closer)
{
    if (level == LITRYN_LITERAL_BRACES)
    {
        if (braces_hold(text, length))
        {
            return level;
        }
        level = 0;
    }
    while (literal_closes(text, length, level, separate_closer))
    {
        ++level;
    }
    return level;
}

static size_t literal_changed(const unsigned char *text, size_t length, size_t level, bool listing,
                              bool open_line, bool close_line, bool *add_open, bool *add_close)
{
    const bool first_line = length && (text[0] == '\n' || text[0] == '\r');
    size_t last = length;
    while (listing && last && (text[last - 1] == ' ' || text[last - 1] == '\t'))
    {
        --last;
    }
    const bool last_line =
        length && (last ? text[last - 1] == '\n' || text[last - 1] == '\r' : listing && open_line);
    /* A line ending after the opener makes the one before the closer a delimiter too.
     * A listing's closer gets a line of its own where the text ends with a blank one. */
    const bool ended = last_line && !close_line;
    *add_open = !open_line && (first_line || (listing && ended));
    *add_close = ended && (open_line || *add_open);
    return litryn_literal_level(text, length, level, close_line || *add_close);
}

litryn_result litryn_general_respelled(const general_context *c, const scope *s,
                                       const unsigned char *text, size_t length, const char *ending,
                                       respelling *out)
{
    litryn_syntax_node_info body = {0};
    unsigned char opener = 0;
    const litryn_result r = node(c, s->body, &body);
    if (r != LITRYN_OK || !byte_at(c, body.start, &opener))
    {
        return r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    *out = (respelling){
        .open = body.start, .open_end = s->open_end, .close = s->close_start, .close_end = s->end};
    const size_t level = opener == '{' ? LITRYN_LITERAL_BRACES : s->open_end - body.start - 2;
    if (ending)
    {
        size_t from;
        size_t to;
        bool open;
        bool close;
        litryn_general_payload(c, s, &from, &to);
        out->level = literal_changed(text, length, level, s->kind == SCOPE_VERBATIM,
                                     from > s->open_end, to < s->close_start, &open, &close);
        out->add_open = open ? ending : NULL;
        out->add_close = close ? ending : NULL;
    }
    else
    {
        out->level = litryn_literal_level(text, length, level, false);
    }
    out->needed = out->level != level;
    return LITRYN_OK;
}

litryn_result litryn_general_listing_append(litryn_vector *out, const unsigned char *text,
                                            size_t length, const unsigned char *indent,
                                            size_t width, bool lead, bool more, const char *ending)
{
    if (!width)
    {
        return litryn_general_append_lines(out, text, length, ending);
    }
    /* Count the new lines holding anything, including the line of text that moves to
     * the end. Reserve once, as a short paste can need a long prefix on each line. */
    const size_t ending_length = strlen(ending);
    size_t lines = lead;
    size_t extra = 0;
    for (size_t i = 0; i < length; ++i)
    {
        if (text[i] == '\n')
        {
            extra += ending_length - 1;
            lines += i + 1 < length ? text[i + 1] != '\n' : more;
        }
    }
    const size_t left = SIZE_MAX - out->length;
    if (length > left || extra > left - length || lines > (left - length - extra) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result r =
        litryn_vector_reserve_exact(out, out->length + length + extra + lines * width);
    r = r == LITRYN_OK && lead ? append(out, indent, width) : r;
    for (size_t i = 0; r == LITRYN_OK && i < length;)
    {
        const unsigned char *const lf = memchr(text + i, '\n', length - i);
        const size_t end = lf ? (size_t)(lf - text) + 1 : length;
        r = append(out, text + i, end - i - (lf != NULL));
        r = r == LITRYN_OK && lf ? append(out, ending, ending_length) : r;
        if (r == LITRYN_OK && lf && (end < length ? text[end] != '\n' : more))
        {
            r = append(out, indent, width);
        }
        i = end;
    }
    return r;
}

litryn_result litryn_general_listing_paste(const general_context *c, const scope *s, size_t *at,
                                           const unsigned char *text, size_t length,
                                           const char *ending, litryn_vector *tail,
                                           litryn_vector *bytes, respelling *spelled,
                                           const respelling **out)
{
    size_t from;
    size_t to;
    litryn_general_payload(c, s, &from, &to);
    if (*at < from || *at > to)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t first = 0;
    size_t width = 0;
    litryn_vector full = {0};
    litryn_vector indent = {0};
    litryn_result r = litryn_vector_init(&full, c->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&indent, c->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_listing_indent(c->source, from, to - from, &first, &width) : r;
    r = r == LITRYN_OK ? append_source(c, &indent, first, first + width) : r;
    r = r == LITRYN_OK ? append_source(c, &full, from, *at) : r;
    /* Replace the hidden start of a blank line, or leave it empty where the
     * first line of the paste holds nothing, as in a one-line edit. */
    bool lead = false;
    if (r == LITRYN_OK && width)
    {
        const unsigned char *const p = full.data;
        size_t line = full.length;
        while (line && (p[line - 1] == ' ' || p[line - 1] == '\t'))
        {
            --line;
        }
        if (full.length - line <= width && (!line || p[line - 1] == '\n' || p[line - 1] == '\r'))
        {
            *at = from + line;
            full.length = line;
            lead = text[0] != '\n';
        }
    }
    const size_t kept = full.length;
    const bool joins = tail && tail->length;
    const bool more = joins && *(const unsigned char *)tail->data != '\n';
    r = r == LITRYN_OK ? litryn_general_listing_append(&full, text, length, indent.data, width,
                                                       lead, more, ending)
                       : r;
    const size_t caret = full.length;
    r = r == LITRYN_OK && joins
            ? litryn_general_listing_append(&full, tail->data, tail->length, indent.data, width,
                                            false, false, ending)
            : r;
    r = r == LITRYN_OK ? litryn_general_respelled(c, s, full.data, full.length, ending, spelled)
                       : r;
    if (r == LITRYN_OK)
    {
        *out = spelled->needed || spelled->add_open || spelled->add_close ? spelled : NULL;
        const unsigned char *const payload = full.data;
        r = append(bytes, payload + kept, caret - kept);
        if (r == LITRYN_OK && joins && (width || *ending != '\n'))
        {
            litryn_vector_clear(tail);
            r = append(tail, payload + caret, full.length - caret);
        }
    }
    litryn_vector_destroy(&indent);
    litryn_vector_destroy(&full);
    return r;
}

litryn_result litryn_general_codes_joined(const general_context *c, const scope codes[2], size_t a,
                                          size_t b, const unsigned char *typed, size_t length,
                                          respelling spelled[2], const respelling *out[2])
{
    size_t own[2] = {LITRYN_LITERAL_BRACES, LITRYN_LITERAL_BRACES};
    bool parted = true;
    litryn_vector text = {0};
    litryn_result r = litryn_vector_init(&text, c->allocator, 1, 1);
    for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
    {
        size_t from = 0;
        size_t to = 0;
        unsigned char opener = 0;
        litryn_syntax_node_info body;
        const size_t half = text.length;
        const scope *const code = &codes[i];
        litryn_general_payload(c, code, &from, &to);
        const bool line = from > code->open_end; /* A group's alone: its opener's. */
        from = i ? b : from;
        to = i ? to : a;
        r = node(c, code->body, &body);
        r = r == LITRYN_OK && from < to ? append_source(c, &text, from, to) : r;
        r = r == LITRYN_OK && !i && length ? append(&text, typed, length) : r;
        if (r != LITRYN_OK)
        {
            break;
        }
        if (byte_at(c, body.start, &opener) && opener != '{')
        {
            own[i] = code->open_end - body.start - 2;
        }
        parted = parted && r == LITRYN_OK && own[i] != LITRYN_LITERAL_BRACES && !line &&
                 text.length > half &&
                 !braces_hold((const unsigned char *)text.data + half, text.length - half);
        spelled[i] = (respelling){.open = body.start,
                                  .open_end = code->open_end,
                                  .close = code->close_start,
                                  .close_end = code->end,
                                  .needed = true};
    }
    /* Braces come before the group that has no `=`. */
    size_t level = parted ? LITRYN_LITERAL_BRACES : own[0] + 1 < own[1] + 1 ? own[0] : own[1];
    if (r == LITRYN_OK)
    {
        level = litryn_literal_level(text.data, text.length, level, false);
    }
    for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
    {
        spelled[i].level = level;
        out[i] = own[i] != level ? &spelled[i] : NULL;
    }
    litryn_vector_destroy(&text);
    return r;
}

litryn_result litryn_general_literal_delimiter(litryn_vector *out, char bracket, size_t level)
{
    if (level == LITRYN_LITERAL_BRACES)
    {
        return push_byte(out, bracket == '[' ? '{' : '}');
    }
    litryn_result r = push_byte(out, (unsigned char)bracket);
    for (size_t i = 0; r == LITRYN_OK && i < level; ++i)
    {
        r = push_byte(out, '=');
    }
    return r == LITRYN_OK ? push_byte(out, (unsigned char)bracket) : r;
}

litryn_result litryn_general_listing_text(const general_context *c, const scope *owner, size_t from,
                                          size_t to, litryn_vector *out)
{
    size_t payload = 0;
    size_t payload_end = 0;
    size_t line = from;
    litryn_general_payload(c, owner, &payload, &payload_end);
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
    for (size_t p = from; r == LITRYN_OK && p < end; ++p)
    {
        if (!byte_at(c, p, &x))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (x == '\n' || x == '\r')
        {
            r = push_byte(out, '\n');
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
            r = push_byte(out, x);
        }
    }
    return r;
}

litryn_result litryn_general_listing_to_text(const general_context *c, const scope *owner,
                                             size_t from, size_t to, bool left, bool line_start,
                                             litryn_vector *out)
{
    litryn_vector text = {0};
    litryn_result r = litryn_vector_init(&text, c->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_general_listing_text(c, owner, from, to, &text) : r;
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
            r = litryn_general_encode_typed(out, t + piece, i - piece, piece == 0 && left, false,
                                            false);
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

litryn_result litryn_general_text_to_literal(const general_context *c, size_t id, size_t from,
                                             size_t to, litryn_vector *out, bool *fits)
{
    litryn_result r = LITRYN_OK;
    for (size_t child = child_reaching(c, id, from);
         r == LITRYN_OK && *fits && child != LITRYN_SYNTAX_NONE; child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const size_t start = info.start;
        const size_t end = info.start + info.length;
        if (end <= from || !info.length)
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
            /* `\\-` is a discretionary hyphen, no character; `\\--` is two hyphens. */
            unsigned char x = 0;
            if (!(info.length == 2 && byte_at(c, start + 1, &x) && x == '-') ||
                (byte_at(c, end, &x) && x == '-'))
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
            r = litryn_general_text_to_literal(c, child, from, to, out, fits);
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
                litryn_general_payload(c, &sc, &a, &b);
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

/* After an opening `[`, whether any `=` and `[` stand at offset `at` of edits[i]'s insert or past
 * it (planned_byte), which a command there would take as its body (LANGUAGE "12. Rules"). */
static bool literal_opener(const general_context *c, const litryn_general_edit *g, size_t i,
                           size_t at)
{
    int byte = planned_byte(c, g, i, at);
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
        const bool literal = next == '[' && literal_opener(c, g, i, q + end + 1);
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

/* The inserts borrow the plan's bytes while their seams are read. Renew the pointers
 * whenever writing an escape may have moved those bytes. */
static void point_inserts(litryn_general_edit *g)
{
    litryn_source_edit *const all = g->edits.data;
    const size_t *const offsets = g->offsets.data;
    for (size_t i = 0; i < g->edits.length; ++i)
    {
        all[i].insert =
            all[i].insert_length ? (const unsigned char *)g->bytes.data + offsets[i] : NULL;
    }
}

/* `text` of the plan's own at `within` in what g->edits[i] inserts. *place is where it stands in
 * the document the edits make. */
static litryn_result written_within(litryn_general_edit *g, size_t i, size_t within,
                                    const char *text, size_t *place)
{
    const size_t length = strlen(text);
    const size_t end = g->bytes.length;
    const litryn_result r = append(&g->bytes, text, length);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_edit *const e = g->edits.data;
    size_t *const offsets = g->offsets.data;
    unsigned char *const bytes = g->bytes.data;
    offsets[i] = e[i].insert_length ? offsets[i] : end; /* Among no other's bytes. */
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

/* The same at the place `at` of the source, in the edit that starts there or as one. */
static litryn_result written_there(litryn_general_edit *g, size_t at, const char *text,
                                   size_t *place)
{
    const litryn_source_edit *const all = g->edits.data;
    for (size_t i = 0; i < g->edits.length; ++i)
    {
        if (all[i].start == at)
        {
            /* Before what goes there, or behind what is inserted. */
            return written_within(g, i, all[i].delete_length ? 0 : all[i].insert_length, text,
                                  place);
        }
    }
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

/* Places in the document a plan's edits make, which move with what is written there. */
typedef struct made_places
{
    size_t *at, count;
} made_places;

/* Those from `from` on go `by` further. */
static void places_move(made_places places, size_t from, size_t by)
{
    for (size_t i = 0; i < places.count; ++i)
    {
        places.at[i] += places.at[i] >= from ? by : 0;
    }
}

/* Whether what the source holds at `at`, right after a command's name, is its options or body. */
static bool own_opens(const general_context *c, size_t at)
{
    unsigned char byte = 0;
    if (!byte_at(c, at, &byte) || byte != '[')
    {
        return byte == '{' || byte == '(';
    }
    while (byte_at(c, ++at, &byte) && byte == '=')
    {
    }
    return at < c->length && byte == '[';
}

/* Ends each command name of the source that an edit brings before what would go on with it
 * (litryn_edit_name_needs_end), before the dot of the qualified name it would make too. Its own
 * body or options, brackets, which shield_openers keeps text, and a group that no command has,
 * which litryn_general_edit_extends_problem finds, need no end. The places at it stay after it. */
static litryn_result end_names(const general_context *c, litryn_general_edit *g, made_places places)
{
    for (size_t i = 0; i < g->edits.length; ++i)
    {
        litryn_source_edit *const e = (litryn_source_edit *)g->edits.data + i;
        if (!e->start || (i && e[-1].start + e[-1].delete_length >= e->start))
        {
            continue;
        }
        const size_t offset = ((const size_t *)g->offsets.data)[i];
        const int next = planned_byte(c, g, i, offset);
        const int beyond = next == '.' || next == '[' ? planned_byte(c, g, i, offset + 1) : -1;
        if (!litryn_edit_name_needs_end(next, beyond) || next == '{' ||
            (next == '[' && (beyond == '[' || beyond == '=')))
        {
            continue;
        }
        bool dotted = false;
        if (!litryn_general_bare_command_before(
                c, e->start, litryn_edit_name_needs_end('.', next) ? &dotted : NULL))
        {
            continue;
        }
        if ((!dotted && own_opens(c, e->start)) || !prose_at(c, e->start - 1))
        {
            continue;
        }
        size_t place;
        e->start -= dotted;
        e->delete_length += dotted;
        const litryn_result r = written_within(
            g, i, 0, dotted ? LITRYN_EDIT_NAME_END "." : LITRYN_EDIT_NAME_END, &place);
        if (r != LITRYN_OK)
        {
            return r;
        }
        places_move(places, place + dotted, sizeof(LITRYN_EDIT_NAME_END) - 1);
    }
    return LITRYN_OK;
}

/* What the plan's edits change of comments (litryn_source_comment_changes), but for the comments it
 * writes again. */
typedef struct plan_comments
{
    const general_context *c;
    const litryn_general_edit *g;
    litryn_vector *openers; /* The `--` that a backslash keeps text; NULL to ask for any change. */
    bool changed;
    litryn_result r;
} plan_comments;

static bool comment_changed(void *user, const litryn_comment_change *change)
{
    plan_comments *const p = user;
    const litryn_general_edit *const g = p->g;
    const bool inserted = change->within != SIZE_MAX;
    if (inserted)
    {
        const size_t at = ((const size_t *)g->offsets.data)[change->edit] + change->within;
        if (at >= g->comment_start && at < g->comment_end)
        {
            return true;
        }
    }
    p->changed = true;
    if (!p->openers)
    {
        return false;
    }
    const size_t place =
        inserted ? ((const litryn_source_edit *)g->edits.data)[change->edit].start : change->at;
    if (change->opens && !(inserted && g->pasted) && prose_at(p->c, place))
    {
        p->r = litryn_vector_append(p->openers, change, 1);
    }
    return p->r == LITRYN_OK;
}

/* A backslash of the plan's at `within` of what its edit `i` inserts, or, where that is SIZE_MAX,
 * at `at` of the source. The places there stay before it. */
static litryn_result shield_put(litryn_general_edit *g, size_t i, size_t within, size_t at,
                                made_places places)
{
    size_t place;
    const litryn_result r = within != SIZE_MAX ? written_within(g, i, within, "\\", &place)
                                               : written_there(g, at, "\\", &place);
    if (r == LITRYN_OK)
    {
        places_move(places, place + 1, 1);
        point_inserts(g);
    }
    return r;
}

/* Two hyphens that come to stand first on their line would open a comment, and brackets that come
 * to follow a command be its body (FRONTEND "Comments and Lua", LANGUAGE "12. Rules"): a backslash
 * before them keeps them text. */
static litryn_result shield_openers(const general_context *c, litryn_general_edit *g,
                                    made_places places)
{
    litryn_vector openers;
    litryn_result r = litryn_vector_init(&openers, c->allocator, sizeof(litryn_comment_change),
                                         _Alignof(litryn_comment_change));
    plan_comments p = {c, g, &openers, false, LITRYN_OK};
    point_inserts(g);
    r = r == LITRYN_OK ? litryn_source_comment_changes(c->source, c->revision, g->edits.data,
                                                       g->edits.length, comment_changed, &p)
                       : r;
    r = r == LITRYN_OK ? p.r : r;
    /* The last first: the places of those before it stay. */
    for (size_t i = openers.length; r == LITRYN_OK && i-- > 0;)
    {
        const litryn_comment_change x = ((const litryn_comment_change *)openers.data)[i];
        r = shield_put(g, x.edit, x.within, x.at, places);
    }
    litryn_vector_destroy(&openers);
    for (size_t i = g->edits.length; r == LITRYN_OK && i-- > 0;)
    {
        const litryn_source_edit *const e = (const litryn_source_edit *)g->edits.data + i;
        size_t at;
        litryn_authored_edit_measurement work = {0};
        r = litryn_edit_literal_join(c->source, c->syntax, g->edits.data, g->edits.length, i, &at,
                                     &work);
        r = r == LITRYN_OK && at != SIZE_MAX
                ? shield_put(g, i, at == e->start && e->insert_length ? 0 : SIZE_MAX, at, places)
                : r;
    }
    return r;
}

/* Whether the plan leaves each `--` what it is, a comment's opener or text (FRONTEND "Comments and
 * Lua"). */
static litryn_result comments_stay(const general_context *c, const litryn_general_edit *g,
                                   bool *out)
{
    plan_comments p = {c, g, NULL, false, LITRYN_OK};
    const litryn_result r = litryn_source_comment_changes(c->source, c->revision, g->edits.data,
                                                          g->edits.length, comment_changed, &p);
    *out = r == LITRYN_OK && !p.changed;
    return r;
}

/* What stands beside the plan's edits reads as it did; *out whether every comment does. */
static litryn_result seams_settle(const general_context *c, litryn_general_edit *g,
                                  made_places places, bool *out)
{
    litryn_result r = end_names(c, g, places);
    r = r == LITRYN_OK ? shield_openers(c, g, places) : r;
    return r == LITRYN_OK ? comments_stay(c, g, out) : r;
}

litryn_result litryn_general_commit(const general_context *c, const planned_edit *edits,
                                    size_t count, size_t caret,
                                    litryn_authored_edit_affinity affinity,
                                    litryn_authored_edit_post_kind post_kind,
                                    litryn_general_edit *g, bool *planned)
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
    if (g->code)
    {
        point_inserts(g);
        *planned = true;
    }
    else
    {
        end_atoms(c, g, &caret);
        r = seams_settle(c, g, (made_places){&caret, 1}, planned);
    }
    if (r != LITRYN_OK)
    {
        return r;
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
    litryn_general_payload(c, s, &payload, &payload_end);
    litryn_vector text = {0};
    litryn_result r = litryn_vector_init(&text, c->allocator, 1, 1);
    from = from > payload ? from : payload;
    to = to < payload_end ? to : payload_end;
    r = r == LITRYN_OK && from < to ? append_source(c, &text, from, to) : r;
    r = r == LITRYN_OK && length ? append(&text, typed, length) : r;
    r = r == LITRYN_OK ? litryn_general_respelled(c, s, text.data, text.length, NULL, spelled) : r;
    litryn_vector_destroy(&text);
    *out = r == LITRYN_OK && spelled->needed ? spelled : NULL;
    return r;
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

litryn_result litryn_general_shown_caret(const general_context *c, size_t start,
                                         litryn_general_edit *g)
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
        (x == '\n' || x == '\r' || (x == '}' && !g->goes_on) || (row && x == '|')))
    {
        g->post.start = back;
        g->post.start_affinity = g->post.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
    return LITRYN_OK;
}

litryn_result litryn_general_lines(const general_context *c, litryn_general_edit *g, size_t count,
                                   span indent)
{
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = append(&g->bytes, g->ending, strlen(g->ending));
    }
    return r == LITRYN_OK && count ? append_source(c, &g->bytes, indent.start, indent.end) : r;
}

static const char *const endings[] = {"\n", "\r\n", "\r"};

litryn_result litryn_general_create(litryn_allocator allocator, const litryn_source *source,
                                    litryn_u64 revision, litryn_authored_edit_line_ending ending,
                                    litryn_general_edit **out)
{
    litryn_general_edit *g = NULL;
    litryn_result r =
        litryn_allocate(allocator, sizeof(*g), _Alignof(litryn_general_edit), (void **)&g);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *g = (litryn_general_edit){
        .allocator = allocator, .source = source, .revision = revision, .ending = endings[ending]};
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

litryn_result litryn_general_edit_batch(const litryn_general_edit *g, const litryn_source *source,
                                        const litryn_source_edit **edits, size_t *count)
{
    if (!g || !source || !edits || !count || source != g->source)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != g->revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    *edits = g->edits.data;
    *count = g->edits.length;
    return LITRYN_OK;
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

litryn_result litryn_general_edit_seams(litryn_allocator allocator, const litryn_source *source,
                                        litryn_u64 revision, const litryn_syntax_tree *syntax,
                                        litryn_vector *edits, litryn_vector *bytes, size_t *places,
                                        size_t count, bool *stays)
{
    if (!source || !syntax || !edits || !bytes || !places || !stays)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    general_context c;
    litryn_general_edit *g = NULL;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    c.allocator = allocator;
    *stays = false;
    r = litryn_general_create(allocator, source, revision, LITRYN_AUTHORED_EDIT_LINE_LF, &g);
    const litryn_source_edit *const given = edits->data;
    for (size_t i = 0; r == LITRYN_OK && i < edits->length; ++i)
    {
        const size_t offset = g->bytes.length;
        r = append(&g->bytes, given[i].insert, given[i].insert_length);
        r = r == LITRYN_OK ? litryn_vector_append(&g->edits, &given[i], 1) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&g->offsets, &offset, 1) : r;
    }
    r = r == LITRYN_OK ? seams_settle(&c, g, (made_places){places, count}, stays) : r;
    if (r == LITRYN_OK && *stays)
    {
        /* Those that touch as one, their bytes the caller's. */
        bytes->length = edits->length = 0;
        r = litryn_edits_compose(g->edits.data, g->edits.length, NULL, 0, edits, bytes);
        r = r == LITRYN_OK
                ? litryn_general_edit_hyphens(source, revision, syntax, edits, places, count)
                : r;
        *stays = r == LITRYN_OK &&
                 !litryn_general_edit_extends_problem(source, syntax, edits->data, edits->length);
    }
    litryn_general_edit_destroy(g);
    return r;
}
