#include "edit_general_internal.h"

#include "authored_plan.h"
#include "edit_fragment.h"
#include "listing_indent.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/vector.h"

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

/* The atoms the plan writes, each ended by LITRYN_EDIT_NAME_END until end_atoms drops it. */
static const char *const written_atoms[] = {"\\newline", "\\blankline", "\\space", "\\tab"};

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

static litryn_result literal_respelled(const general_context *c, const scope *s,
                                       const unsigned char *text, size_t length, respelling *out)
{
    litryn_syntax_node_info body;
    unsigned char opener = 0;
    const litryn_result r = node(c, s->body, &body);
    *out = (respelling){body.start, s->open_end, s->close_start, s->end, 0, false};
    if (r != LITRYN_OK || s->kind != SCOPE_LITERAL || !byte_at(c, body.start, &opener))
    {
        return r;
    }
    if (opener == '{')
    {
        out->needed = !braces_hold(text, length);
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

litryn_result litryn_general_codes_joined(const general_context *c, const scope codes[2], size_t a,
                                          size_t b, const unsigned char *typed, size_t length,
                                          respelling spelled[2], const respelling *out[2])
{
    size_t own[2] = {GENERAL_BRACES, GENERAL_BRACES};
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
        if (r == LITRYN_OK && byte_at(c, body.start, &opener) && opener != '{')
        {
            own[i] = code->open_end - body.start - 2;
        }
        parted = parted && r == LITRYN_OK && own[i] != GENERAL_BRACES && !line &&
                 text.length > half &&
                 !braces_hold((const unsigned char *)text.data + half, text.length - half);
        spelled[i] =
            (respelling){body.start, code->open_end, code->close_start, code->end, 0, true};
    }
    /* Braces come before the group that has no `=`. */
    size_t level = parted ? GENERAL_BRACES : own[0] + 1 < own[1] + 1 ? own[0] : own[1];
    while (r == LITRYN_OK &&
           (level == GENERAL_BRACES ? !braces_hold(text.data, text.length)
                                    : litryn_literal_closes(text.data, text.length, level)))
    {
        ++level;
    }
    for (size_t i = 0; i < 2; ++i)
    {
        spelled[i].level = level;
        out[i] = own[i] != level ? &spelled[i] : NULL;
    }
    litryn_vector_destroy(&text);
    return r;
}

litryn_result litryn_general_literal_delimiter(litryn_vector *out, char bracket, size_t level)
{
    if (level == GENERAL_BRACES)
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

litryn_result litryn_general_listing_to_text(const general_context *c, const scope *owner,
                                             size_t from, size_t to, bool left, bool line_start,
                                             litryn_vector *out)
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
            i += within != SIZE_MAX ? 1 : 2; /* The same edit once more: it may bring others. */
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
    r = r == LITRYN_OK ? literal_respelled(c, s, text.data, text.length, spelled) : r;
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
