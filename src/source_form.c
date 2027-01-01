/* The form of the source the editor writes (source_form.h). */
#include "source_form.h"
#include "parser_cursor.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result try_result = (expression); \
        if (try_result != LITRYN_OK) \
        { \
            return try_result; \
        } \
    } while (0)

const char *litryn_form_line_ending(const litryn_source *source, litryn_u64 revision)
{
    litryn_parser_cursor cursor;
    if (litryn_parser_cursor_init(source, revision, &cursor) != LITRYN_OK)
    {
        return "\n";
    }
    while (cursor.position < cursor.length)
    {
        const int byte = litryn_parser_peek(&cursor, 0);
        if (byte == '\r')
        {
            return litryn_parser_peek(&cursor, 1) == '\n' ? "\r\n" : "\r";
        }
        if (byte == '\n')
        {
            return "\n";
        }
        litryn_parser_advance(&cursor, 1);
    }
    return "\n";
}

litryn_result litryn_form_indent_width(const litryn_source *source, litryn_u64 revision, size_t at,
                                       size_t *width, bool *blank)
{
    size_t used = 0;
    char byte = 0;
    while (used < at)
    {
        TRY(litryn_source_copy(source, revision, at - used - 1, 1, &byte));
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        ++used;
    }
    *blank = used == at || byte == '\n' || byte == '\r';
    *width = used;
    return LITRYN_OK;
}

/* The `width` bytes from `at` as an indent (litryn_form_indent). */
static litryn_result indent_from(const litryn_source *source, litryn_u64 revision,
                                 litryn_allocator a, size_t at, size_t width, char **indent)
{
    if (width > SIZE_MAX - 3)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char *text = NULL;
    TRY(litryn_allocate(a, width + 3, 1, (void **)&text));
    const litryn_result r =
        width ? litryn_source_copy(source, revision, at, width, text) : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        litryn_deallocate(a, text, width + 3, 1);
        return r;
    }
    memcpy(text + width, "  ", 3);
    *indent = text;
    return LITRYN_OK;
}

litryn_result litryn_form_indent(const litryn_source *source, litryn_u64 revision,
                                 litryn_allocator a, size_t at, char **indent, size_t *width,
                                 bool *blank)
{
    *indent = NULL;
    TRY(litryn_form_indent_width(source, revision, at, width, blank));
    return indent_from(source, revision, a, at - *width, *width, indent);
}

litryn_result litryn_form_line_begin(const litryn_source *source, litryn_u64 revision, size_t from,
                                     size_t at, size_t *out)
{
    char held[1024]; /* The bytes before `at`, more of them the longer the line is. */
    size_t some = 32;
    while (at > from)
    {
        const size_t n = at - from < some ? at - from : some;
        TRY(litryn_source_copy(source, revision, at - n, n, held));
        for (size_t i = n; i; --i, --at)
        {
            if (held[i - 1] == '\n' || held[i - 1] == '\r')
            {
                *out = at;
                return LITRYN_OK;
            }
        }
        some = some < sizeof(held) ? 2 * some : some;
    }
    *out = at;
    return LITRYN_OK;
}

litryn_result litryn_form_line_indent(const litryn_source *source, litryn_u64 revision,
                                      litryn_allocator a, size_t at, char **indent, size_t *width,
                                      bool *blank)
{
    *indent = NULL;
    size_t start;
    TRY(litryn_form_line_begin(source, revision, 0, at, &start));
    size_t text = start; /* The first byte of the line that is no space, or `at`. */
    char byte = ' ';
    while (text < at)
    {
        TRY(litryn_source_copy(source, revision, text, 1, &byte));
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        ++text;
    }
    *blank = text == at;
    *width = text - start;
    return indent_from(source, revision, a, start, *width, indent);
}

void litryn_form_indent_release(litryn_allocator a, char *indent, size_t width)
{
    if (indent)
    {
        litryn_deallocate(a, indent, width + 3, 1);
    }
}

litryn_result litryn_form_put(litryn_vector *out, const char *bytes, size_t length)
{
    return length ? litryn_vector_append(out, bytes, length) : LITRYN_OK;
}

/* Append a fresh declaration, its continuation lines indented by `width` bytes of `indent`. */
static litryn_result indented_record(litryn_vector *out, const char *record, size_t length,
                                     const char *eol, const char *indent, size_t width)
{
    const size_t newline = strlen(eol);
    size_t from = 0;
    for (size_t i = 0; i < length; ++i)
    {
        if (i + newline <= length && !memcmp(record + i, eol, newline))
        {
            TRY(litryn_form_put(out, record + from, i + newline - from));
            TRY(litryn_form_put(out, indent, width));
            i += newline - 1;
            from = i + 1;
        }
    }
    return litryn_form_put(out, record + from, length - from);
}

litryn_result litryn_form_body_insertion(const litryn_source *source, litryn_u64 revision,
                                         litryn_allocator a, litryn_authored_origin declaration,
                                         litryn_authored_origin body, const char *record,
                                         size_t length, bool fresh, litryn_vector *out,
                                         size_t *start)
{
    const char *eol = litryn_form_line_ending(source, revision);
    const size_t newline = strlen(eol);
    char *indent = NULL;
    size_t width = 0;
    bool blank = false;
    /* The child's indentation is the indent and two spaces; the parent's, its first `width`. */
    if (!body.length)
    {
        TRY(litryn_form_indent(source, revision, a, declaration.start, &indent, &width, &blank));
        const char *const child = blank ? indent : indent + width;
        const size_t child_width = strlen(child);
        *start = declaration.start + declaration.length;
        litryn_result r = litryn_form_put(out, "{", 1);
        r = r == LITRYN_OK ? litryn_form_put(out, eol, newline) : r;
        r = r == LITRYN_OK ? litryn_form_put(out, child, child_width) : r;
        r = r == LITRYN_OK
                ? indented_record(out, record, length, eol, child, fresh ? child_width : 0)
                : r;
        r = r == LITRYN_OK ? litryn_form_put(out, eol, newline) : r;
        r = r == LITRYN_OK ? litryn_form_put(out, indent, blank ? width : 0) : r;
        r = r == LITRYN_OK ? litryn_form_put(out, "}", 1) : r;
        litryn_form_indent_release(a, indent, width);
        return r;
    }
    const size_t close = body.start + body.length - 1;
    TRY(litryn_form_indent(source, revision, a, close, &indent, &width, &blank));
    litryn_result r = LITRYN_OK;
    if (blank)
    {
        const size_t child_width = width + 2;
        *start = close - width;
        r = litryn_form_put(out, indent, child_width);
        r = r == LITRYN_OK
                ? indented_record(out, record, length, eol, indent, fresh ? child_width : 0)
                : r;
        r = r == LITRYN_OK ? litryn_form_put(out, eol, newline) : r;
    }
    else if (body.length == 2)
    {
        litryn_form_indent_release(a, indent, width);
        TRY(litryn_form_indent(source, revision, a, declaration.start, &indent, &width, &blank));
        const char *const child = blank ? indent : indent + width;
        const size_t child_width = strlen(child);
        *start = close;
        r = litryn_form_put(out, eol, newline);
        r = r == LITRYN_OK ? litryn_form_put(out, child, child_width) : r;
        r = r == LITRYN_OK
                ? indented_record(out, record, length, eol, child, fresh ? child_width : 0)
                : r;
        r = r == LITRYN_OK ? litryn_form_put(out, eol, newline) : r;
        r = r == LITRYN_OK ? litryn_form_put(out, indent, blank ? width : 0) : r;
    }
    else
    {
        *start = close;
        r = indented_record(out, record, length, eol, "", 0);
    }
    litryn_form_indent_release(a, indent, width);
    return r;
}

litryn_result litryn_form_vacant_line(const litryn_source *source, litryn_u64 revision, size_t from,
                                      size_t to, size_t *out, bool *lines)
{
    *out = to;
    *lines = false;
    for (size_t at = from; at < to; ++at)
    {
        char byte;
        TRY(litryn_source_copy(source, revision, at, 1, &byte));
        if (byte != '\n' && byte != '\r')
        {
            continue;
        }
        if (*lines)
        {
            *out = at; /* The end of a line holding nothing. */
            return LITRYN_OK;
        }
        *lines = true;
        if (byte == '\r' && at + 1 < to)
        {
            TRY(litryn_source_copy(source, revision, at + 1, 1, &byte));
            at += byte == '\n';
        }
        *out = at + 1;
    }
    return LITRYN_OK;
}

litryn_result litryn_form_blanks(const litryn_source *source, litryn_u64 revision, size_t at,
                                 int step, size_t limit, size_t *to, unsigned *endings)
{
    unsigned lf = 0;
    unsigned cr = 0;
    while (at != limit)
    {
        char byte;
        TRY(litryn_source_copy(source, revision, step > 0 ? at : at - 1, 1, &byte));
        if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r')
        {
            break;
        }
        lf += byte == '\n';
        cr += byte == '\r';
        at = step > 0 ? at + 1 : at - 1;
    }
    *to = at;
    const unsigned most = lf > cr ? lf : cr;
    *endings = most > 2 ? 2 : most;
    return LITRYN_OK;
}

litryn_result litryn_form_parting(const litryn_source *source, litryn_u64 revision,
                                  litryn_allocator a, size_t at, int step, unsigned endings,
                                  litryn_vector *out, size_t *from, size_t *until)
{
    const size_t limit = step > 0 ? litryn_source_length(source) : 0;
    size_t to;
    unsigned written;
    size_t width;
    bool blank;
    char byte = 0;
    *from = at;
    *until = at;
    TRY(litryn_form_blanks(source, revision, at, step, limit, &to, &written));
    if (to != limit)
    {
        TRY(litryn_source_copy(source, revision, step > 0 ? to : to - 1, 1, &byte));
    }
    if (to == limit || byte == (step > 0 ? '}' : '{') || written >= endings)
    {
        return LITRYN_OK;
    }
    const char *const eol = litryn_form_line_ending(source, revision);
    const size_t later = step > 0 ? to : at; /* What starts the second line. */
    if (written)
    {
        TRY(litryn_form_indent_width(source, revision, later, &width, &blank));
        *from = later - width;
        *until = *from;
        return litryn_form_put(out, eol, strlen(eol));
    }
    *from = step > 0 ? at : to;
    *until = later;
    char *indent = NULL;
    TRY(litryn_form_line_indent(source, revision, a, at, &indent, &width, &blank));
    litryn_result r = LITRYN_OK;
    for (unsigned k = 0; r == LITRYN_OK && k < endings; ++k)
    {
        r = litryn_form_put(out, eol, strlen(eol));
    }
    r = r == LITRYN_OK ? litryn_form_put(out, indent, width) : r;
    litryn_form_indent_release(a, indent, width);
    return r;
}

/* The bytes of the line ending `at` (`back`: before it), 0 where none is, past the spaces there
 * when `past` is given, *past then standing beside the ending. */
static litryn_result ending_beside(const litryn_source *source, litryn_u64 revision, size_t at,
                                   bool back, size_t *past, size_t *out)
{
    const size_t length = litryn_source_length(source);
    char byte = 0;
    *out = 0;
    while (back ? at > 0 : at < length)
    {
        TRY(litryn_source_copy(source, revision, back ? at - 1 : at, 1, &byte));
        if (!past || (byte != ' ' && byte != '\t'))
        {
            break;
        }
        at = back ? at - 1 : at + 1;
        byte = 0;
    }
    if (past)
    {
        *past = at;
    }
    if (byte != '\n' && byte != '\r')
    {
        return LITRYN_OK;
    }
    const char first = byte;
    *out = 1;
    if (back ? first == '\n' && at > 1 : first == '\r' && at + 1 < length)
    {
        TRY(litryn_source_copy(source, revision, back ? at - 2 : at + 1, 1, &byte));
        *out += byte == (back ? '\r' : '\n');
    }
    return LITRYN_OK;
}

litryn_result litryn_form_own_line(const litryn_source *source, litryn_u64 revision, size_t at,
                                   size_t end, bool *own, size_t *from, size_t *until)
{
    size_t indent;
    size_t past;
    size_t ending;
    *from = at;
    *until = end;
    TRY(litryn_form_indent_width(source, revision, at, &indent, own));
    TRY(ending_beside(source, revision, end, false, &past, &ending));
    *own = *own && (ending || past == litryn_source_length(source));
    if (!*own)
    {
        return LITRYN_OK;
    }
    *from = at - indent;
    *until = past + ending;
    size_t before;
    TRY(ending_beside(source, revision, *from, true, NULL, &before));
    const size_t line = *from - before; /* The end of the line before it. */
    size_t empty = 0;
    char byte = '{';
    TRY(ending_beside(source, revision, line, true, NULL, &empty));
    if (line)
    {
        TRY(litryn_source_copy(source, revision, line - 1, 1, &byte));
    }
    if (!empty && byte != '{')
    {
        return LITRYN_OK;
    }
    TRY(ending_beside(source, revision, *until, false, &past, &ending));
    if (ending)
    {
        *until = past + ending;
        return LITRYN_OK;
    }
    byte = '}';
    if (past < litryn_source_length(source))
    {
        TRY(litryn_source_copy(source, revision, past, 1, &byte));
    }
    *from = empty && byte == '}' ? line : *from;
    return LITRYN_OK;
}

litryn_result litryn_form_line(const litryn_source *source, litryn_u64 revision, litryn_allocator a,
                               size_t at, size_t until, bool deeper, const char *record,
                               size_t length, litryn_vector *out, size_t *lead)
{
    const char *const eol = litryn_form_line_ending(source, revision);
    const size_t newline = strlen(eol);
    const size_t end = litryn_source_length(source);
    char *indent = NULL;
    size_t width = 0;
    bool blank = false;
    TRY(litryn_form_line_indent(source, revision, a, at, &indent, &width, &blank));
    const size_t child = deeper && !blank ? width + 2 : width;
    /* What the line goes on with, past the spaces there. */
    char next = '\n';
    litryn_result r = LITRYN_OK;
    for (size_t k = until; r == LITRYN_OK && k < end; ++k)
    {
        r = litryn_source_copy(source, revision, k, 1, &next);
        if (next != ' ' && next != '\t')
        {
            break;
        }
        next = '\n';
    }
    const bool on = next != '\n' && next != '\r';
    r = r == LITRYN_OK && !blank ? litryn_form_put(out, eol, newline) : r;
    r = r == LITRYN_OK && !blank ? litryn_form_put(out, indent, child) : r;
    *lead = out->length;
    r = r == LITRYN_OK ? litryn_form_put(out, record, length) : r;
    r = r == LITRYN_OK && on ? litryn_form_put(out, eol, newline) : r;
    r = r == LITRYN_OK && on ? litryn_form_put(out, indent, next == '}' ? blank ? 0 : width : child)
                             : r;
    litryn_form_indent_release(a, indent, width);
    return r;
}

/* The starts of those lines, ascending, in `starts`. */
static litryn_result moved_lines(const litryn_source *source, litryn_u64 revision,
                                 const litryn_form_lines *lines, litryn_vector *starts)
{
    litryn_parser_cursor cursor;
    litryn_parser_cursor was;
    TRY(litryn_parser_cursor_init(source, revision, &cursor));
    TRY(litryn_parser_cursor_init(source, revision, &was));
    TRY(litryn_parser_cursor_seek(&cursor, lines->from));
    TRY(litryn_parser_cursor_seek(&was, lines->was));
    while (cursor.position < lines->until)
    {
        const size_t newline = litryn_parser_newline(&cursor);
        litryn_parser_advance(&cursor, newline ? newline : 1);
        if (!newline)
        {
            continue;
        }
        const size_t start = cursor.position;
        size_t same = 0;
        while (same < lines->width &&
               litryn_parser_peek(&cursor, 0) == litryn_parser_peek(&was, same))
        {
            litryn_parser_advance(&cursor, 1);
            ++same;
        }
        while (litryn_parser_peek(&cursor, 0) == ' ' || litryn_parser_peek(&cursor, 0) == '\t')
        {
            litryn_parser_advance(&cursor, 1);
        }
        if (same == lines->width && cursor.position < lines->until &&
            !litryn_parser_newline(&cursor))
        {
            TRY(litryn_vector_append(starts, &start, 1));
        }
    }
    return LITRYN_OK;
}

/* Marks the ascending `starts` in the bytes `at`. */
static void mark_within(litryn_authored_origin at, const size_t *starts, size_t count, bool *data)
{
    size_t low = 0;
    size_t high = at.source_entry ? 0 : count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (starts[middle] < at.start)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    for (; !at.source_entry && low < count && starts[low] - at.start < at.length; ++low)
    {
        data[low] = true;
    }
}

/* Marks the `starts` that node `h` holds as data: in a string, or in a text's literal groups. */
static litryn_result mark_data(const litryn_authored_result *a, litryn_authored_handle h,
                               const size_t *starts, size_t count, bool *data)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(a, h, &n));
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        for (size_t i = 0; i < n.origin_count; ++i)
        {
            litryn_authored_origin at;
            TRY(litryn_authored_result_origin(a, h, i, &at));
            mark_within(at, starts, count, data);
        }
    }
    else if (n.kind == LITRYN_AUTHORED_TEXT)
    {
        size_t fragments = 0;
        TRY(litryn_authored_result_text_fragment_count(a, h, &fragments));
        for (size_t i = 0; i < fragments; ++i)
        {
            litryn_authored_text_fragment f;
            TRY(litryn_authored_result_text_fragment(a, h, i, &f));
            if (f.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
            {
                mark_within(f.origin, starts, count, data);
            }
        }
    }
    return LITRYN_OK;
}

/* `edits` with one for each of the `count` lines `starts` of the parts `lines` that is not `data`.
 */
static litryn_result merge_lines(const litryn_form_lines *lines, const size_t *starts,
                                 const bool *data, size_t count, const litryn_vector *edits,
                                 litryn_vector *out)
{
    const litryn_source_edit *const own = edits->data;
    size_t next = 0;
    size_t reached = 0; /* The end of the edit before. */
    for (size_t i = 0; i < count; ++i)
    {
        while (starts[i] >= lines->until)
        {
            ++lines;
        }
        const size_t place = starts[i] + lines->kept;
        for (; next < edits->length && own[next].start < place; ++next)
        {
            reached = own[next].start + own[next].delete_length;
            TRY(litryn_vector_append(out, own + next, 1));
        }
        const bool taken = reached > starts[i] ||
                           (next < edits->length && own[next].delete_length &&
                            own[next].start < starts[i] + (lines->width ? lines->width : 1));
        if (!data[i] && !taken)
        {
            litryn_source_edit edit = {.start = place,
                                       .delete_length = lines->width - lines->kept,
                                       .insert = lines->put_length ? lines->put : NULL,
                                       .insert_length = lines->put_length};
            if (next < edits->length && own[next].start == place && !edit.insert_length)
            {
                /* What is written at the line's start takes the place of what goes there. */
                edit.insert = own[next].insert;
                edit.insert_length = own[next++].insert_length;
            }
            TRY(litryn_vector_append(out, &edit, 1));
        }
    }
    return next < edits->length ? litryn_vector_append(out, own + next, edits->length - next)
                                : LITRYN_OK;
}

litryn_result litryn_form_move_lines(const litryn_source *source, litryn_u64 revision,
                                     const litryn_authored_result *authored, litryn_allocator a,
                                     const litryn_form_lines *lines, size_t count,
                                     litryn_vector *edits)
{
    litryn_vector starts;
    litryn_vector merged;
    bool *data = NULL;
    TRY(litryn_vector_init(&starts, a, sizeof(size_t), _Alignof(size_t)));
    litryn_result r =
        litryn_vector_init(&merged, a, sizeof(litryn_source_edit), _Alignof(litryn_source_edit));
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = moved_lines(source, revision, &lines[i], &starts);
    }
    const size_t moved = starts.length;
    if (r == LITRYN_OK && moved)
    {
        r = litryn_allocate(a, moved * sizeof(bool), _Alignof(bool), (void **)&data);
    }
    if (r == LITRYN_OK && data)
    {
        memset(data, 0, moved * sizeof(bool));
        for (litryn_authored_handle h = litryn_authored_handle_null();
             r == LITRYN_OK && litryn_authored_result_next_node(authored, &h);)
        {
            r = mark_data(authored, h, starts.data, moved, data);
        }
        r = r == LITRYN_OK ? merge_lines(lines, starts.data, data, moved, edits, &merged) : r;
        litryn_deallocate(a, data, moved * sizeof(bool), _Alignof(bool));
        if (r == LITRYN_OK)
        {
            const litryn_vector was = *edits;
            *edits = merged;
            merged = was;
        }
    }
    litryn_vector_destroy(&merged);
    litryn_vector_destroy(&starts);
    return r;
}

bool litryn_form_compact(const litryn_source *source, litryn_u64 revision,
                         litryn_authored_origin list, bool compact)
{
    litryn_parser_cursor c;
    if (!list.length || litryn_parser_cursor_init(source, revision, &c) != LITRYN_OK ||
        litryn_parser_cursor_seek(&c, list.start) != LITRYN_OK)
    {
        return compact;
    }
    c.code = true;
    const size_t end = list.start + list.length;
    c.length = end < c.length ? end : c.length;
    while (c.position < c.length)
    {
        if (litryn_form_pass(&c))
        {
            continue;
        }
        const int byte = litryn_parser_peek(&c, 0);
        const int after = litryn_parser_peek(&c, 1);
        /* A separator ending its line says nothing of the spacing within one. */
        if ((byte == ':' || byte == ',') && after >= 0 && after != '\n' && after != '\r')
        {
            return after != ' ' && after != '\t';
        }
        litryn_parser_advance(&c, 1);
    }
    return compact;
}

litryn_form_place litryn_form_option(const litryn_source *source, litryn_u64 revision,
                                     litryn_authored_origin list, size_t at, bool compact)
{
    litryn_form_place place = {.start = list.length ? at : list.start,
                               .before = list.length ? "" : "("};
    const size_t end = list.start + list.length;
    size_t next = place.start;
    size_t line = SIZE_MAX; /* The last line ending before the option there. */
    char byte = ')';
    while (next < end)
    {
        if (litryn_source_copy(source, revision, next, 1, &byte) != LITRYN_OK)
        {
            byte = ')';
            break;
        }
        if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r')
        {
            break;
        }
        line = byte == '\n' || byte == '\r' ? next : line;
        ++next;
    }
    if (byte == ')')
    {
        memcpy(place.after, list.length ? "" : ")", list.length ? 1 : 2);
        return place;
    }
    place.start = next;
    snprintf(place.after, sizeof(place.after), "%s", litryn_form_comma(compact));
    if (line == SIZE_MAX)
    {
        return place;
    }
    if (line > list.start && litryn_source_copy(source, revision, line, 1, &byte) == LITRYN_OK &&
        byte == '\n' && litryn_source_copy(source, revision, line - 1, 1, &byte) == LITRYN_OK &&
        byte == '\r')
    {
        --line;
    }
    if (next - line < sizeof(place.after) - 1 &&
        litryn_source_copy(source, revision, line, next - line, place.after + 1) == LITRYN_OK)
    {
        place.after[0] = ',';
        place.after[1 + next - line] = 0;
    }
    return place;
}

/* The end of the literal group opening at `at`, `[[…]]` or `[=[…]=]`; `at` where none does. */
static size_t literal_end(const char *text, size_t length, size_t at)
{
    size_t open = at + 1;
    while (open < length && text[open] == '=')
    {
        ++open;
    }
    if (open >= length || text[open] != '[')
    {
        return at;
    }
    const size_t marks = open - at;
    for (size_t i = open + 1; i + marks < length; ++i)
    {
        if (text[i] == ']' && text[i + marks] == ']' &&
            !memcmp(text + i + 1, text + at + 1, marks - 1))
        {
            return i + marks + 1;
        }
    }
    return length;
}

size_t litryn_form_tight(char *options, size_t length)
{
    size_t kept = 0;
    size_t braces = 0;
    size_t literal = 0; /* The end of the last literal group. */
    bool quoted = false;
    bool escaped = false;
    for (size_t i = 0; i < length; ++i)
    {
        const char c = options[i];
        if (!quoted && !braces && i >= literal)
        {
            const char last = kept ? options[kept - 1] : 0;
            if (c == ' ' && (last == '(' || last == ',' || last == ':'))
            {
                continue;
            }
            literal = c == '[' ? literal_end(options, length, i) : literal;
        }
        options[kept++] = c;
        if (i < literal || escaped)
        {
            escaped = false;
        }
        else if (c == '\\' && (quoted || braces))
        {
            escaped = true;
        }
        else if (c == '"' && !braces)
        {
            quoted = !quoted;
        }
        else if (!quoted && (c == '{' || (braces && c == '}')))
        {
            braces = c == '{' ? braces + 1 : braces - 1;
        }
    }
    return kept;
}

bool litryn_form_pass(litryn_parser_cursor *c)
{
    const int byte = litryn_parser_peek(c, 0);
    if (litryn_parser_comment_opens(*c))
    {
        litryn_parser_comment(c);
        return true;
    }
    if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || byte == '_')
    {
        do
        {
            litryn_parser_advance(c, 1);
        } while (litryn_parser_name_continues(litryn_parser_peek(c, 0), litryn_parser_peek(c, 1)));
        return true;
    }
    size_t marks = 1; /* `[[`, `[=[`: what its close repeats. */
    while (byte == '[' && litryn_parser_peek(c, marks) == '=')
    {
        ++marks;
    }
    const bool literal = byte == '[' && litryn_parser_peek(c, marks) == '[';
    if (!literal && byte != '"' && byte != '{')
    {
        return false;
    }
    size_t depth = 1;
    litryn_parser_advance(c, literal ? marks + 1 : 1);
    while (depth && c->position < c->length)
    {
        const int at = litryn_parser_peek(c, 0);
        size_t wide = 1;
        if (literal)
        {
            size_t same = 1;
            while (at == ']' && same < marks && litryn_parser_peek(c, same) == '=')
            {
                ++same;
            }
            const bool closes = at == ']' && same == marks && litryn_parser_peek(c, same) == ']';
            depth -= closes;
            wide = closes ? marks + 1 : 1;
        }
        else if (at == '\\')
        {
            wide = c->length - c->position > 1 ? 2 : 1;
        }
        else if (byte == '"')
        {
            depth -= at == '"';
        }
        else
        {
            depth = depth + (at == '{') - (at == '}');
        }
        litryn_parser_advance(c, wide);
    }
    return true;
}

litryn_result litryn_form_list(const litryn_authored_result *authored, litryn_authored_handle call,
                               litryn_authored_origin *list)
{
    *list = (litryn_authored_origin){0};
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, call, &n));
    for (size_t i = 0; i < n.origin_count && !list->length; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(authored, call, i, &o));
        *list = o.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST ? o : *list;
    }
    return LITRYN_OK;
}

/* How source writes a byte in a quoted string (LANGUAGE §12): `"`, `\`, newline and tab escaped,
 * "" for a control byte it cannot write, NULL for the byte itself. */
static const char *string_escape(char c)
{
    return c == '"'                  ? "\\\""
           : c == '\\'               ? "\\\\"
           : c == '\n'               ? "\\n"
           : c == '\t'               ? "\\t"
           : (unsigned char)c < 0x20 ? ""
                                     : NULL;
}

litryn_result litryn_form_string(litryn_spelling *out, const char *value, size_t length)
{
    TRY(litryn_spelling_append(out, "\"", 1));
    size_t from = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const char *escape = string_escape(value[i]);
        if (escape && !escape[0])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (escape)
        {
            TRY(litryn_spelling_append(out, value + from, i - from));
            TRY(litryn_spelling_append(out, escape, 2));
            from = i + 1;
        }
    }
    TRY(litryn_spelling_append(out, value + from, length - from));
    return litryn_spelling_append(out, "\"", 1);
}
