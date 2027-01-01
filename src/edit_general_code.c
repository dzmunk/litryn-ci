/* An edit whose two ends stand in the text of one `\\verb` or `\\verbatim` (LANGUAGE "Code and
 * listings"): the bytes are the text, with no escapes and no structure in them, so what is typed
 * stands as it is. Its delimiters change where they would not read the new text back, and a
 * listing's lines keep the indentation they share, which it does not show. */
#include "edit_general_internal.h"
#include "listing_indent.h"

#include <string.h>

/* The text as it stands. */
typedef struct code_text
{
    const unsigned char *bytes;
    size_t length;
    size_t first, shared; /* The first line that has all of the indentation, and its length. */
} code_text;

static bool ending(unsigned char byte)
{
    return byte == '\n' || byte == '\r';
}

/* The line holding `at`: where it starts, and where what it shows does. */
static span line_of(const code_text *t, size_t at)
{
    span line = {at, at};
    while (line.start && !ending(t->bytes[line.start - 1]))
    {
        --line.start;
    }
    line.end = line.start;
    while (line.end < t->length && line.end - line.start < t->shared &&
           (t->bytes[line.end] == ' ' || t->bytes[line.end] == '\t'))
    {
        ++line.end;
    }
    return line;
}

static bool line_ends(const code_text *t, size_t at)
{
    return at >= t->length || ending(t->bytes[at]);
}

/* What `typed` in the place of *range writes, appended to `out`, the range grown by what goes with
 * it. A place in indentation that is not shown is that line's first. A line that a typed line
 * ending begins takes the shared indentation where it holds anything; so does one that holds less
 * of it, typed on or joined by what the edit deletes; and a line it leaves with nothing loses its
 * own. */
static litryn_result lines_typed(const code_text *t, span *range, const unsigned char *typed,
                                 size_t length, const char *line_ending, litryn_vector *out)
{
    const span last = line_of(t, range->end);
    const span line = line_of(t, range->start);
    range->start = range->start < line.end ? line.end : range->start;
    range->end = range->end < last.end ? last.end : range->end;
    const bool empty = length ? typed[0] == '\n' : line_ends(t, range->end);
    const bool lead = !empty && line.end - line.start < t->shared;
    range->start = lead || (empty && range->start == line.end) ? line.start : range->start;
    const unsigned char *const indent = t->shared ? t->bytes + t->first : NULL;
    return litryn_general_listing_append(out, typed, length, indent, t->shared, lead,
                                         !line_ends(t, range->end), line_ending);
}

/* `edit`, whose bytes are the plan's last, as one with that before it where they touch. */
static void edit_put(planned_edit edits[3], size_t *count, planned_edit edit)
{
    planned_edit *const before = *count ? &edits[*count - 1] : NULL;
    if (before && before->end == edit.start)
    {
        before->end = edit.end;
        before->length += edit.length;
    }
    else if (edit.start != edit.end || edit.length)
    {
        edits[(*count)++] = edit;
    }
}

/* The delimiter `[`, or `]` that ends it, with the line ending that `line` sets the text apart by,
 * in the place of [from, to). */
static litryn_result delimiter_put(litryn_general_edit *g, char bracket, size_t level,
                                   const char *line, size_t from, size_t to, planned_edit edits[3],
                                   size_t *count)
{
    const size_t at = g->bytes.length;
    litryn_result r = line && bracket == ']' ? append(&g->bytes, line, strlen(line)) : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_general_literal_delimiter(&g->bytes, bracket, level) : r;
    r = r == LITRYN_OK && line && bracket == '[' ? append(&g->bytes, line, strlen(line)) : r;
    if (r == LITRYN_OK)
    {
        edit_put(edits, count, (planned_edit){from, to, at, g->bytes.length - at});
    }
    return r;
}

/* The edit [range->start, range->end) of the text, from the body's place `body` on, `made` what it
 * leaves of it: what is typed, and the delimiters that hold the text then. */
static litryn_result code_written(const general_context *c, const scope *s, size_t body, span range,
                                  const litryn_vector *typed, const litryn_vector *made,
                                  litryn_general_edit *g, bool *planned)
{
    respelling spelled;
    litryn_result r = litryn_general_respelled(c, s, made->data, made->length, g->ending, &spelled);
    planned_edit edits[3] = {{0}};
    size_t count = 0;
    size_t caret = body + range.start + typed->length;
    if (r == LITRYN_OK && (spelled.needed || spelled.add_open))
    {
        r = delimiter_put(g, '[', spelled.level, spelled.add_open, spelled.open, spelled.open_end,
                          edits, &count);
        caret += r == LITRYN_OK ? edits[0].length - (edits[0].end - edits[0].start) : 0;
    }
    const size_t at = g->bytes.length;
    r = r == LITRYN_OK ? append(&g->bytes, typed->data, typed->length) : r;
    edit_put(edits, &count,
             (planned_edit){body + range.start, body + range.end, at, typed->length});
    if (r == LITRYN_OK && (spelled.needed || spelled.add_close))
    {
        r = delimiter_put(g, ']', spelled.level, spelled.add_close, spelled.close,
                          spelled.close_end, edits, &count);
    }
    g->code = true;
    return r == LITRYN_OK
               ? litryn_general_commit(c, edits, count, caret, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                       LITRYN_AUTHORED_EDIT_POST_TEXT, g, planned)
               : r;
}

litryn_result litryn_general_plan_code(const general_context *c, const scope *s, size_t *a,
                                       size_t *b, const unsigned char *typed, size_t length,
                                       litryn_general_edit *g, bool *planned, bool *whole)
{
    size_t body = 0;
    size_t end = 0;
    litryn_general_payload(c, s, &body, &end);
    const size_t from = *a < body ? body : *a > end ? end : *a;
    const size_t to = *b < body ? body : *b > end ? end : *b;
    litryn_vector text;
    litryn_vector written = {0};
    litryn_vector made = {0};
    litryn_result r = litryn_vector_init(&text, c->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&written, c->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&made, c->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? append_source(c, &text, body, end) : r;
    code_text t = {.bytes = text.data, .length = text.length, .first = body};
    if (r == LITRYN_OK && s->kind == SCOPE_VERBATIM)
    {
        r = litryn_listing_indent(c->source, body, t.length, &t.first, &t.shared);
    }
    t.first -= body;
    span range = {from - body, to - body};
    r = r == LITRYN_OK ? lines_typed(&t, &range, typed, length, g->ending, &written) : r;
    const bool nothing =
        !range.start && range.end == t.length &&
        (!length || (s->kind == SCOPE_LITERAL && litryn_general_edit_endings(typed, length)));
    if (r == LITRYN_OK && whole && nothing)
    {
        *whole = true;
        *a = body;
        *b = end;
    }
    else if (r == LITRYN_OK)
    {
        r = append(&made, t.bytes, range.start);
        r = r == LITRYN_OK ? append(&made, written.data, written.length) : r;
        if (r == LITRYN_OK && range.end < t.length)
        {
            r = append(&made, t.bytes + range.end, t.length - range.end);
        }
        r = r == LITRYN_OK ? code_written(c, s, body, range, &written, &made, g, planned) : r;
    }
    litryn_vector_destroy(&made);
    litryn_vector_destroy(&written);
    litryn_vector_destroy(&text);
    return r;
}
