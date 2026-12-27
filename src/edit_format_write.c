/* The source as the changes of selected text leave it (edit_format.h). Between two pieces stand the
 * commands that end after the one and start before the other: those the source has there and keeps
 * stay as they are written, a changed one has its options changed in place, one that goes is taken
 * out, with its lines where its braces stand on lines of their own, and a new one is written right
 * beside the text it holds. */
#include "edit_format_internal.h"

#include <string.h>

#include "authored_edit_context.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "document_config.h"
#include "source_form.h"
#include "syntax_internal.h"

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

#define NONE LITRYN_FORMAT_NONE

/* One place of the source written anew: [start, end) taken out and `length` bytes from `at` of
 * litryn_format_text.bytes written. */
typedef struct format_patch
{
    size_t start, end;
    size_t at, length;
} format_patch;

/* The lines of a command whose braces stand on lines of their own, `own`: its opening's from
 * `line` to the start of the next, `next`, `indent` spaces deep; and its closing's from the end of
 * the one before, `last`. */
typedef struct format_lines
{
    bool own;
    size_t line, next, last;
    size_t indent;
    size_t body, inner; /* The first line of those between that holds something. */
} format_lines;

typedef struct format_writer
{
    litryn_format_text *t;
    litryn_vector patches; /* format_patch, ascending. */
    size_t floor;          /* The first of them of the present place, */
    bool opens;            /* where openings are written, the innermost first. */
    litryn_vector parted;  /* size_t: the commands not all they held stands in any more. */
    litryn_vector spelled; /* Bytes of an option's change. */
    litryn_vector gone;    /* size_t: the commands whose opening is not in its place any more. */
    bool refused;          /* A comment would be lost. */
    size_t from;           /* Where the selection starts, */
    bool barred;           /* and whether a `|` there is escaped. */
} format_writer;

static litryn_result source_byte(const litryn_format_text *t, size_t at, unsigned char *out)
{
    return litryn_source_copy(t->request.source, t->request.revision, at, 1, out);
}

static bool line_ends(unsigned char byte)
{
    return byte == '\n' || byte == '\r';
}

/* The spaces and tabs from `at` on, before `until`. */
static litryn_result blanks_after(const litryn_format_text *t, size_t at, size_t until, size_t *out)
{
    unsigned char byte = ' ';
    *out = at;
    while (*out < until)
    {
        TRY(source_byte(t, *out, &byte));
        if (byte != ' ' && byte != '\t')
        {
            return LITRYN_OK;
        }
        ++*out;
    }
    return LITRYN_OK;
}

static litryn_result lines_of(const litryn_format_text *t, const litryn_format_scope *s,
                              format_lines *out)
{
    const litryn_source *const source = t->request.source;
    size_t width;
    size_t at;
    unsigned char byte = 0;
    bool blank;
    *out = (format_lines){0};
    TRY(litryn_form_indent_width(source, t->request.revision, s->start, &out->indent, &blank));
    out->line = s->start - out->indent;
    TRY(blanks_after(t, s->open_end, s->close, &at));
    if (!blank || at == s->close)
    {
        return LITRYN_OK;
    }
    TRY(source_byte(t, at, &byte));
    if (!line_ends(byte))
    {
        return LITRYN_OK;
    }
    out->next = at + 1;
    if (byte == '\r' && out->next < s->close)
    {
        TRY(source_byte(t, out->next, &byte));
        out->next += byte == '\n';
    }
    TRY(litryn_form_indent_width(source, t->request.revision, s->close, &width, &blank));
    out->last = s->close - width;
    if (!blank || out->last <= out->next)
    {
        return LITRYN_OK;
    }
    TRY(source_byte(t, --out->last, &byte));
    if (byte == '\n')
    {
        TRY(source_byte(t, out->last - 1, &byte));
        out->last -= byte == '\r';
    }
    /* The first line that holds something says how deep they stand. */
    for (size_t line = out->next; line < out->last; line = at)
    {
        TRY(blanks_after(t, line, out->last, &at));
        out->body = line;
        out->inner = at - line;
        TRY(at < out->last ? source_byte(t, at, &byte) : LITRYN_OK);
        if (at < out->last && !line_ends(byte))
        {
            break;
        }
        at += at < out->last;
    }
    out->own = true;
    return LITRYN_OK;
}

/* What is written ------------------------------------------------------------------------- */

static litryn_result put(litryn_format_text *t, const void *bytes, size_t length)
{
    return litryn_vector_append(&t->bytes, bytes, length);
}

static litryn_result put_source(litryn_format_text *t, size_t from, size_t until)
{
    TRY(litryn_vector_reserve(&t->bytes, t->bytes.length + until - from));
    TRY(litryn_source_copy(t->request.source, t->request.revision, from, until - from,
                           (unsigned char *)t->bytes.data + t->bytes.length));
    t->bytes.length += until - from;
    return LITRYN_OK;
}

/* The bytes at `at` of t->bytes themselves put again at its end. */
static litryn_result put_again(litryn_format_text *t, size_t at, size_t length)
{
    TRY(litryn_vector_reserve(&t->bytes, t->bytes.length + length));
    memcpy((unsigned char *)t->bytes.data + t->bytes.length, litryn_format_bytes_at(t, at), length);
    t->bytes.length += length;
    return LITRYN_OK;
}

/* A patch of what was put from `at` on, in its place among those of the present place. */
static litryn_result patch(format_writer *w, size_t start, size_t end, size_t at)
{
    const format_patch p = {start, end, at, w->t->bytes.length - at};
    TRY(litryn_vector_append(&w->patches, &p, 1));
    format_patch *const all = w->patches.data;
    for (size_t i = w->patches.length - 1;
         i > w->floor && (w->opens ? all[i - 1].start >= start : all[i - 1].start > start); --i)
    {
        all[i] = all[i - 1];
        all[i - 1] = p;
    }
    return LITRYN_OK;
}

static litryn_result drop(format_writer *w, size_t start, size_t end)
{
    return patch(w, start, end, w->t->bytes.length);
}

/* A command's opening written from its options. */
static litryn_result put_composed(litryn_format_text *t, const litryn_format_command *m)
{
    const char *const mark = litryn_format_mark_of(m->kind).opening;
    if (mark)
    {
        return put(t, mark, strlen(mark));
    }
    bool compact = t->request.compact;
    if (m->scope != NONE)
    {
        litryn_authored_origin list;
        TRY(litryn_form_list(t->request.authored, litryn_format_scope_at(t, m->scope)->node,
                             &list));
        compact = litryn_form_compact(t->request.source, t->request.revision, list, compact);
    }
    const char *const name = m->kind == LITRYN_FORMAT_COLOR   ? "\\color("
                             : m->kind == LITRYN_FORMAT_BLOCK ? "\\block("
                                                              : "\\format(";
    TRY(put(t, name, strlen(name)));
    for (size_t i = 0; i < m->option_count; ++i)
    {
        const litryn_format_option o = *litryn_format_option_at(t, m->options + i);
        const char *const comma = litryn_form_comma(compact);
        const char *const colon = litryn_form_colon(compact);
        TRY(i ? put(t, comma, strlen(comma)) : LITRYN_OK);
        if (m->kind == LITRYN_FORMAT_COLOR)
        {
            /* A colour by its parts is the list itself. */
            const bool parts = *litryn_format_bytes_at(t, o.value) == '(';
            t->bytes.length -= parts;
            TRY(put_again(t, o.value, o.value_length));
            t->bytes.length -= parts;
            continue;
        }
        if (!o.subject)
        {
            TRY(put_again(t, o.name, o.name_length));
            TRY(put(t, colon, strlen(colon)));
        }
        TRY(put_again(t, o.value, o.value_length));
    }
    return put(t, "){", 2);
}

static bool option_same(const litryn_format_text *t, const litryn_format_option *a,
                        const litryn_format_option *b)
{
    return a->name_length == b->name_length && a->subject == b->subject &&
           !memcmp(litryn_format_bytes_at(t, a->name), litryn_format_bytes_at(t, b->name),
                   a->name_length);
}

/* One option of a changed command as litryn_options_plan is told it, `was` in the source. */
static litryn_result option_told(const litryn_format_text *t, const litryn_format_option *was,
                                 const litryn_format_option *now, litryn_vector *changes,
                                 const char **subject)
{
    const litryn_format_option *const o = now ? now : was;
    if (was && now && was->value_length == now->value_length &&
        !memcmp(litryn_format_bytes_at(t, was->value), litryn_format_bytes_at(t, now->value),
                now->value_length))
    {
        return LITRYN_OK;
    }
    if (o->subject)
    {
        *subject = now ? (const char *)litryn_format_bytes_at(t, now->value) : "";
        return LITRYN_OK;
    }
    const litryn_option_change change = {.name = (const char *)litryn_format_bytes_at(t, o->name),
                                         .spelling =
                                             now ? litryn_format_bytes_at(t, now->value) : NULL,
                                         .length = now ? now->value_length : 0};
    return litryn_vector_append(changes, &change, 1);
}

/* The edit of the source that makes a command's own opening that of `m`. */
static litryn_result options_change(format_writer *w, const litryn_format_command *m,
                                    litryn_source_edit *out)
{
    const litryn_format_text *const t = w->t;
    const litryn_format_scope *const s = litryn_format_scope_at(t, m->scope);
    const litryn_format_command *const was = litryn_format_command_at(t, m->scope);
    const char *subject = NULL;
    litryn_vector changes;
    TRY(litryn_vector_init(&changes, t->request.allocator, sizeof(litryn_option_change),
                           _Alignof(litryn_option_change)));
    litryn_result r = LITRYN_OK;
    for (size_t side = 0; side < 2; ++side)
    {
        const litryn_format_command *const one = side ? m : was;
        const litryn_format_command *const other = side ? was : m;
        for (size_t i = 0; r == LITRYN_OK && i < one->option_count; ++i)
        {
            const litryn_format_option *const o = litryn_format_option_at(t, one->options + i);
            const litryn_format_option *same = NULL;
            for (size_t j = 0; !same && j < other->option_count; ++j)
            {
                const litryn_format_option *const p =
                    litryn_format_option_at(t, other->options + j);
                same = option_same(t, o, p) ? p : NULL;
            }
            /* Each option once: those of the source first, then those it has not. */
            r = !side   ? option_told(t, o, same, &changes, &subject)
                : !same ? option_told(t, NULL, o, &changes, &subject)
                        : LITRYN_OK;
        }
    }
    w->spelled.length = 0;
    r = r == LITRYN_OK ? litryn_options_plan(t->request.allocator, t->request.source,
                                             t->request.source_id, t->request.revision,
                                             t->request.authored, s->node, subject, changes.data,
                                             changes.length, &w->spelled, out, t->request.compact)
                       : r;
    litryn_vector_destroy(&changes);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* A comment among its options, or one written twice: it stays as it is. */
        w->t->left = w->t->commented = true;
        *out = (litryn_source_edit){.start = s->start};
        return LITRYN_OK;
    }
    return r;
}

/* The opening of `m` put, as the command it stands for is written where it is another copy of
 * that. */
static litryn_result put_opening(format_writer *w, const litryn_format_command *m)
{
    litryn_format_text *const t = w->t;
    const litryn_format_scope *const s =
        m->scope == NONE ? NULL : litryn_format_scope_at(t, m->scope);
    const bool bare = m->kind == LITRYN_FORMAT_FORMAT || m->kind == LITRYN_FORMAT_COLOR ||
                      m->kind == LITRYN_FORMAT_BLOCK;
    if (!s || s->kind != m->kind || (m->kind == LITRYN_FORMAT_COLOR && !m->written))
    {
        return put_composed(t, m);
    }
    for (size_t i = s->start; bare && i < s->open_end; ++i)
    {
        unsigned char byte;
        TRY(source_byte(t, i, &byte));
        if (line_ends(byte))
        {
            return put_composed(t, m); /* Options on lines of their own are written once. */
        }
    }
    if (m->written)
    {
        return put_source(t, s->start, s->open_end);
    }
    litryn_source_edit edit;
    TRY(options_change(w, m, &edit));
    TRY(put_source(t, s->start, edit.start));
    TRY(put(t, edit.insert, edit.insert_length));
    return put_source(t, edit.start + edit.delete_length, s->open_end);
}

/* The spaces before a command's opening, on a new line. */
static litryn_result put_line(litryn_format_text *t, const format_lines *lines)
{
    const char *const ending = litryn_form_line_ending(t->request.source, t->request.revision);
    TRY(put(t, ending, strlen(ending)));
    return put_source(t, lines->line, lines->line + lines->indent);
}

/* The places between two pieces ----------------------------------------------------------- */

static litryn_result note_parted(format_writer *w, size_t scope)
{
    for (size_t i = 0; i < w->parted.length; ++i)
    {
        if (((const size_t *)w->parted.data)[i] == scope)
        {
            return LITRYN_OK;
        }
    }
    return litryn_vector_append(&w->parted, &scope, 1);
}

static litryn_result opening_drop(format_writer *w, size_t scope)
{
    const litryn_format_scope *const s = litryn_format_scope_at(w->t, scope);
    format_lines lines;
    TRY(litryn_vector_append(&w->gone, &scope, 1));
    TRY(lines_of(w->t, s, &lines));
    TRY(lines.own ? note_parted(w, scope) : LITRYN_OK);
    return lines.own ? drop(w, lines.line, lines.next) : drop(w, s->start, s->open_end);
}

static litryn_result closing_drop(format_writer *w, size_t scope)
{
    const litryn_format_scope *const s = litryn_format_scope_at(w->t, scope);
    format_lines lines;
    TRY(lines_of(w->t, s, &lines));
    TRY(lines.own ? note_parted(w, scope) : LITRYN_OK);
    return drop(w, lines.own ? lines.last : s->close, s->end);
}

/* A command's closing written at `at`, after the text it holds: another copy of a block written on
 * lines of its own closes on one too. */
static litryn_result closing_write(format_writer *w, const litryn_format_command *m, size_t at)
{
    litryn_format_text *const t = w->t;
    const size_t from = t->bytes.length;
    if (m->scope == NONE || litryn_format_scope_at(t, m->scope)->kind != LITRYN_FORMAT_CODE)
    {
        format_lines lines = {0};
        if (m->scope != NONE && litryn_format_scope_at(t, m->scope)->block)
        {
            TRY(lines_of(t, litryn_format_scope_at(t, m->scope), &lines));
        }
        if (lines.own)
        {
            TRY(note_parted(w, m->scope));
            TRY(put_line(t, &lines));
        }
        TRY(put(t, "}", 1));
    }
    else
    {
        const litryn_format_scope *const s = litryn_format_scope_at(t, m->scope);
        TRY(put_source(t, s->close, s->end));
    }
    return patch(w, at, at, from);
}

/* A command's opening written at *at, before the text it holds, and *at put before it. */
static litryn_result opening_write(format_writer *w, const litryn_format_command *m, size_t *at)
{
    litryn_format_text *const t = w->t;
    format_lines lines = {0};
    size_t width = 0;
    bool blank = false;
    if (m->scope != NONE && litryn_format_scope_at(t, m->scope)->block)
    {
        TRY(lines_of(t, litryn_format_scope_at(t, m->scope), &lines));
        TRY(litryn_form_indent_width(t->request.source, t->request.revision, *at, &width, &blank));
    }
    const size_t from = t->bytes.length;
    TRY(put_opening(w, m));
    if (lines.own && blank)
    {
        TRY(note_parted(w, m->scope));
        TRY(put_line(t, &lines));
        *at -= width > lines.indent ? width - lines.indent : 0;
    }
    return patch(w, *at, *at, from);
}

/* A command that stays where it is written, its options as they are now. */
static litryn_result opening_change(format_writer *w, const litryn_format_command *m)
{
    litryn_format_text *const t = w->t;
    const litryn_format_scope *const s = litryn_format_scope_at(t, m->scope);
    if (m->written)
    {
        return LITRYN_OK;
    }
    if (s->kind != m->kind || m->kind == LITRYN_FORMAT_COLOR)
    {
        const size_t from = t->bytes.length;
        TRY(litryn_vector_append(&w->gone, &m->scope, 1));
        TRY(put_composed(t, m));
        return patch(w, s->start, s->open_end, from);
    }
    litryn_source_edit edit;
    TRY(options_change(w, m, &edit));
    const size_t from = t->bytes.length;
    TRY(put(t, edit.insert, edit.insert_length));
    return patch(w, edit.start, edit.start + edit.delete_length, from);
}

/* The one of the commands from `s` out to `common` that `m` stands for, `common` for none. */
static size_t scope_meant(const litryn_format_text *t, const litryn_format_command *m, size_t s,
                          size_t common)
{
    while (s != common && s != m->scope)
    {
        s = litryn_format_scope_at(t, s)->parent;
    }
    return s;
}

/* What stands between piece `at` and the one before it. */
static litryn_result gap_write(format_writer *w, size_t at)
{
    litryn_format_text *const t = w->t;
    const size_t count = t->pieces.length;
    const litryn_format_piece *const after = at < count ? litryn_format_piece_at(t, at) : NULL;
    const litryn_format_piece *const before = at ? litryn_format_piece_at(t, at - 1) : NULL;
    const size_t ending = before ? before->path_count : 0;
    const size_t starting = after ? after->path_count : 0;
    const size_t common =
        before && after ? litryn_format_scopes_common(t, before->scope, after->scope) : NONE;
    size_t shared = 0;
    while (shared < ending && shared < starting &&
           litryn_format_path_at(t, at - 1)[shared] == litryn_format_path_at(t, at)[shared])
    {
        ++shared;
    }
    size_t s = before ? before->scope : NONE;
    size_t place = before ? before->end : 0;
    w->floor = w->patches.length;
    w->opens = false;
    for (size_t k = ending; k-- > shared;)
    {
        const litryn_format_command m =
            *litryn_format_command_at(t, litryn_format_path_at(t, at - 1)[k]);
        const size_t meant = m.scope == NONE ? common : scope_meant(t, &m, s, common);
        if (meant == common)
        {
            TRY(closing_write(w, &m, place));
            continue;
        }
        for (; s != meant; s = litryn_format_scope_at(t, s)->parent)
        {
            TRY(closing_drop(w, s));
        }
        place = litryn_format_scope_at(t, s)->end;
        s = litryn_format_scope_at(t, s)->parent;
    }
    for (; s != common; s = litryn_format_scope_at(t, s)->parent)
    {
        TRY(closing_drop(w, s));
    }
    s = after ? after->scope : NONE;
    place = after ? after->start : 0;
    w->floor = w->patches.length;
    w->opens = true;
    for (size_t k = starting; k-- > shared;)
    {
        const litryn_format_command m =
            *litryn_format_command_at(t, litryn_format_path_at(t, at)[k]);
        const size_t meant = m.scope == NONE ? common : scope_meant(t, &m, s, common);
        if (meant == common)
        {
            TRY(opening_write(w, &m, &place));
            continue;
        }
        for (; s != meant; s = litryn_format_scope_at(t, s)->parent)
        {
            TRY(opening_drop(w, s));
        }
        TRY(opening_change(w, &m));
        place = litryn_format_scope_at(t, s)->start;
        s = litryn_format_scope_at(t, s)->parent;
    }
    for (; s != common; s = litryn_format_scope_at(t, s)->parent)
    {
        TRY(opening_drop(w, s));
    }
    /* Two line endings that nothing parts any more would end the paragraph: one goes. */
    return before && after && before->space && after->space &&
                   before->paragraph == after->paragraph && shared == ending &&
                   shared == starting && before->scope != after->scope
               ? drop(w, after->start, after->end)
               : LITRYN_OK;
}

/* A `|` of piece `at`, which would part two cells where the command round it goes that stood in the
 * braces of a \\row, is escaped there. */
static litryn_result bars_write(format_writer *w, size_t at)
{
    litryn_format_text *const t = w->t;
    const litryn_format_piece p = *litryn_format_piece_at(t, at);
    const size_t round =
        p.path_count
            ? litryn_format_command_at(t, litryn_format_path_at(t, at)[p.path_count - 1])->scope
            : NONE;
    const litryn_format_scope *const s = round == NONE ? NULL : litryn_format_scope_at(t, round);
    if (!s || s->kind != LITRYN_FORMAT_PART || round == p.scope ||
        litryn_authored_handle_is_valid(p.node))
    {
        return LITRYN_OK;
    }
    /* Of the commands that hold others only a \\row has words in its own braces. */
    bool escape = false;
    w->floor = w->patches.length;
    w->opens = false;
    for (size_t i = p.start; i < p.end; ++i)
    {
        unsigned char byte;
        TRY(source_byte(t, i, &byte));
        if (byte == '|' && !escape)
        {
            const size_t from = t->bytes.length;
            TRY(put(t, "\\", 1));
            TRY(patch(w, i, i, from));
            w->barred |= i == w->from;
        }
        escape = byte == '\\' && !escape;
    }
    return LITRYN_OK;
}

/* Whether a command that stands for `scope` is round piece `at`. */
static bool stands_in(const litryn_format_text *t, size_t at, size_t scope)
{
    const size_t *const path = litryn_format_path_at(t, at);
    for (size_t k = 0; k < litryn_format_piece_at(t, at)->path_count; ++k)
    {
        if (litryn_format_command_at(t, path[k])->scope == scope)
        {
            return true;
        }
    }
    return false;
}

litryn_result litryn_format_comment_end(const litryn_format_text *t, size_t at, size_t *end)
{
    litryn_authored_edit_measurement work = {0};
    size_t leaf;
    TRY(litryn_edit_leaf_at(t->request.syntax, at, &leaf, &work));
    const litryn_syntax_record *const record = litryn_syntax_record_at(t->request.syntax, leaf);
    const size_t start = litryn_edit_record_start(t->request.syntax, leaf);
    *end = record->as.node.kind == LITRYN_SYNTAX_COMMENT ? start + record->as.node.length : at;
    return LITRYN_OK;
}

litryn_result litryn_format_opening_comment(const litryn_format_text *t, size_t scope, bool *out)
{
    const litryn_format_scope *const s = litryn_format_scope_at(t, scope);
    unsigned char byte = 0;
    *out = false;
    for (size_t at = s->start; !*out && at < s->open_end; ++at)
    {
        const bool hyphen = byte == '-';
        TRY(source_byte(t, at, &byte));
        if (hyphen && byte == '-')
        {
            /* In a value's string or literal group two hyphens are themselves. */
            size_t end;
            TRY(litryn_format_comment_end(t, at - 1, &end));
            *out = end >= at;
        }
    }
    return LITRYN_OK;
}

/* A comment in an opening taken out of its place is lost where no other copy of it is written. */
static litryn_result comments_kept(format_writer *w)
{
    const litryn_format_text *const t = w->t;
    for (size_t i = 0; !w->refused && i < w->gone.length; ++i)
    {
        const size_t scope = ((const size_t *)w->gone.data)[i];
        const litryn_format_scope *const s = litryn_format_scope_at(t, scope);
        bool comment;
        TRY(litryn_format_opening_comment(t, scope, &comment));
        for (size_t p = s->first; comment && p < s->last; ++p)
        {
            const size_t *const path = litryn_format_path_at(t, p);
            for (size_t k = 0; k < litryn_format_piece_at(t, p)->path_count; ++k)
            {
                const litryn_format_command *const m = litryn_format_command_at(t, path[k]);
                comment = comment && !(m->scope == scope && m->written);
            }
        }
        w->refused = comment;
    }
    return LITRYN_OK;
}

/* The lines after `from` and before `until` stand as deep as the outermost of the commands on
 * lines of their own that piece `at`, among them, stands in no more: from `scope` outwards. */
static litryn_result lines_move(format_writer *w, size_t scope, size_t at, size_t from,
                                size_t until, litryn_vector *edits)
{
    litryn_format_text *const t = w->t;
    format_lines lines;
    format_lines round;
    TRY(lines_of(t, litryn_format_scope_at(t, scope), &lines));
    size_t kept = lines.indent;
    for (size_t s = litryn_format_scope_at(t, scope)->parent; s != NONE && !stands_in(t, at, s);
         s = litryn_format_scope_at(t, s)->parent)
    {
        TRY(lines_of(t, litryn_format_scope_at(t, s), &round));
        if (!round.own)
        {
            break;
        }
        kept = round.indent;
    }
    if (kept >= lines.inner)
    {
        return LITRYN_OK;
    }
    const litryn_form_lines move = {
        .from = from, .until = until, .was = lines.body, .width = lines.inner, .kept = kept};
    return litryn_form_move_lines(t->request.source, t->request.revision, t->request.authored,
                                  t->request.allocator, &move, 1, edits);
}

/* The patches as edits, and those of the lines that stand in a command on lines of its own no
 * more. */
static litryn_result edits_make(format_writer *w, litryn_vector *edits)
{
    litryn_format_text *const t = w->t;
    const litryn_format_piece *const pieces = t->pieces.data;
    const format_patch *const patches = w->patches.data;
    for (size_t i = 0; i < w->patches.length; ++i)
    {
        const litryn_source_edit edit = {
            .start = patches[i].start,
            .delete_length = patches[i].end - patches[i].start,
            .insert = patches[i].length ? litryn_format_bytes_at(t, patches[i].at) : NULL,
            .insert_length = patches[i].length};
        TRY(litryn_vector_append(edits, &edit, 1));
    }
    /* A command read later stands in the others or beside them: its lines go first, by all the
     * commands they leave. */
    for (size_t scope = t->scopes.length; w->parted.length && scope-- > 0;)
    {
        bool parted = false;
        for (size_t i = 0; i < w->parted.length; ++i)
        {
            parted |= ((const size_t *)w->parted.data)[i] == scope;
        }
        const litryn_format_scope *const s = litryn_format_scope_at(t, scope);
        for (size_t i = s->first, next; parted && i < s->last; i = next)
        {
            const bool in = stands_in(t, i, scope);
            for (next = i + 1; next < s->last && stands_in(t, next, scope) == in; ++next)
            {
            }
            size_t until = s->close;
            size_t width;
            bool blank;
            if (next < s->last)
            {
                TRY(litryn_form_indent_width(t->request.source, t->request.revision,
                                             pieces[next].start, &width, &blank));
                until = pieces[next].start - width;
            }
            TRY(in ? LITRYN_OK
                   : lines_move(w, scope, i, i == s->first ? s->open_end - 1 : pieces[i - 1].end,
                                until, edits));
        }
    }
    return LITRYN_OK;
}

/* A byte inside a UTF-8 character, which no edit starts or ends at. */
static bool inside_character(unsigned char byte)
{
    return (byte & 0xC0u) == 0x80u;
}

/* An edit cut to the bytes that change. */
static litryn_result edit_trim(const litryn_format_text *t, litryn_source_edit *e)
{
    const unsigned char *const bytes = e->insert;
    size_t head = 0;
    size_t tail = 0;
    size_t most = e->delete_length < e->insert_length ? e->delete_length : e->insert_length;
    unsigned char byte = 0;
    for (bool same = true; same && head < most;)
    {
        TRY(source_byte(t, e->start + head, &byte));
        same = byte == bytes[head];
        head += same;
    }
    while (head && ((head < e->delete_length && inside_character(byte)) ||
                    (head < e->insert_length && inside_character(bytes[head]))))
    {
        --head;
        TRY(source_byte(t, e->start + head, &byte));
    }
    most -= head;
    for (bool same = true; same && tail < most;)
    {
        TRY(source_byte(t, e->start + e->delete_length - 1 - tail, &byte));
        same = byte == bytes[e->insert_length - 1 - tail];
        tail += same;
    }
    while (tail && inside_character(bytes[e->insert_length - tail]))
    {
        --tail;
    }
    e->start += head;
    e->delete_length -= head + tail;
    e->insert = bytes + head;
    e->insert_length -= head + tail;
    return LITRYN_OK;
}

/* `edits` joined where they touch, in `out`, their bytes in `bytes`. */
static litryn_result edits_join(const litryn_format_text *t, const litryn_vector *edits,
                                litryn_vector *out, litryn_vector *bytes)
{
    const litryn_source_edit *const e = edits->data;
    size_t total = 0;
    for (size_t i = 0; i < edits->length; ++i)
    {
        total += e[i].insert_length;
    }
    out->length = bytes->length = 0;
    TRY(litryn_vector_reserve(bytes, total)); /* The bytes stay where they are written. */
    for (size_t i = 0, next; i < edits->length; i = next)
    {
        const size_t at = bytes->length;
        size_t end = e[i].start;
        for (next = i; next < edits->length && e[next].start <= end; ++next)
        {
            const size_t until = e[next].start + e[next].delete_length;
            end = until > end ? until : end;
            TRY(litryn_vector_append(bytes, e[next].insert, e[next].insert_length));
        }
        const size_t written = bytes->length - at;
        litryn_source_edit joined = {.start = e[i].start,
                                     .delete_length = end - e[i].start,
                                     .insert =
                                         written ? (const unsigned char *)bytes->data + at : NULL,
                                     .insert_length = written};
        TRY(joined.insert_length ? edit_trim(t, &joined) : LITRYN_OK);
        TRY(joined.delete_length || joined.insert_length ? litryn_vector_append(out, &joined, 1)
                                                         : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* A command's name or a line's start that an edit brings text to read as part of: the name is
 * ended, the comment escaped, else *capability says why it cannot be. *ended, the selection ends
 * past a name so ended; *escaped, it starts with what is escaped. */
static litryn_result seams_settle(const litryn_format_text *t, litryn_vector *edits,
                                  const size_t selection[2], bool *ended, bool *escaped,
                                  litryn_authored_edit_capability *capability)
{
    const litryn_format_text_request *const q = &t->request;
    litryn_authored_edit_measurement work = {0};
    litryn_vector plan;
    TRY(litryn_vector_init(&plan, q->allocator, sizeof(litryn_authored_plan_edit),
                           _Alignof(litryn_authored_plan_edit)));
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < edits->length; ++i)
    {
        const litryn_source_edit e = ((const litryn_source_edit *)edits->data)[i];
        r = litryn_vector_append(&plan,
                                 &(litryn_authored_plan_edit){.start = e.start,
                                                              .delete_length = e.delete_length,
                                                              .insert = e.insert,
                                                              .insert_length = e.insert_length},
                                 1);
    }
    litryn_authored_plan_edit *const e = plan.data;
    *ended = *escaped = false;
    for (size_t i = 0;
         r == LITRYN_OK && *capability == LITRYN_AUTHORED_EDIT_CAPABLE && i < 2 * plan.length; ++i)
    {
        const size_t at = i % plan.length;
        bool shields = false, dot = false;
        size_t before = 0;
        if (i < plan.length)
        {
            r = litryn_edit_command_join(q->source, q->syntax, e, plan.length, at, &shields, &dot,
                                         &work, capability);
        }
        else
        {
            r = litryn_edit_comment_join(q->source, q->syntax, e, plan.length, at, &shields,
                                         &before, &work, capability);
        }
        if (*capability != LITRYN_AUTHORED_EDIT_CAPABLE || (shields && e[at].insert_length))
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_CREATION_BOUNDARY;
            break;
        }
        if (r != LITRYN_OK || !shields)
        {
            continue;
        }
        if (i < plan.length)
        {
            /* The name's end, and the dot it goes before, which the edit then takes in. */
            *ended |= e[at].start == selection[1];
            e[at].insert = (const unsigned char *)LITRYN_EDIT_NAME_END ".";
            e[at].insert_length = sizeof(LITRYN_EDIT_NAME_END) - 1 + dot;
            e[at].start -= dot;
            e[at].delete_length += dot;
        }
        else
        {
            /* The escape goes before the hyphens the line starts with, which the edit takes in. */
            *escaped |= !before && e[at].start + e[at].delete_length == selection[0];
            e[at].insert = (const unsigned char *)"\\--";
            e[at].insert_length = 1 + before;
            e[at].start -= before;
            e[at].delete_length += before;
        }
        ((litryn_source_edit *)edits->data)[at] =
            (litryn_source_edit){.start = e[at].start,
                                 .delete_length = e[at].delete_length,
                                 .insert = e[at].insert,
                                 .insert_length = e[at].insert_length};
    }
    litryn_vector_destroy(&plan);
    return r;
}

/* Where the selection stands once the edits are made: from its first piece, past what is written
 * before that but for an escape of its first character, to its last, before what is written after
 * it but for the end of its name. An end `kept` stands beside another paragraph's text: before what
 * is written after a start, past what is before an end. */
static void selection_move(const litryn_vector *edits, size_t selection[2], const bool kept[2],
                           bool ended, bool escaped)
{
    const litryn_source_edit *const e = edits->data;
    const size_t was[2] = {selection[0], selection[1]};
    for (size_t i = 0; i < edits->length; ++i)
    {
        const size_t end = e[i].start + e[i].delete_length;
        for (size_t side = 0; side < 2; ++side)
        {
            const bool before = kept[side] ? !side : side;
            if (before ? e[i].start < was[side] : end <= was[side])
            {
                selection[side] += e[i].insert_length;
                selection[side] -= e[i].delete_length;
            }
            else if (side && !kept[side] && ended && e[i].start == was[side])
            {
                selection[side] += e[i].insert_length;
            }
        }
    }
    selection[0] -= escaped && !kept[0];
}

/* Where an end of the selection stands: on its byte in text that is not parted there, a block of
 * code the change passes by or a `\\verb` it takes whole, else on the first or the `last` of the
 * selected words. */
static size_t selection_end(const litryn_format_text *t, bool last)
{
    const size_t at = last ? t->request.end : t->request.start;
    bool within = t->first == t->last;
    for (size_t i = 0; !within && i < t->pieces.length; ++i)
    {
        const litryn_format_piece *const p = litryn_format_piece_at(t, i);
        within = p->start < at && at < p->end;
    }
    return within ? at
           : last ? litryn_format_piece_at(t, t->last - 1)->end
                  : litryn_format_piece_at(t, t->first)->start;
}

/* Why a change that writes nothing left the words as they are, capable where nothing kept it from
 * them. */
static litryn_authored_edit_capability nothing_written(const litryn_format_text *t)
{
    return !t->left       ? LITRYN_AUTHORED_EDIT_CAPABLE
           : t->commented ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA
                          : LITRYN_AUTHORED_EDIT_UNSUPPORTED_SHARED_FORMAT;
}

litryn_result litryn_format_text_edits(litryn_format_text *t, litryn_vector *edits,
                                       litryn_vector *bytes, size_t selection[2],
                                       litryn_authored_edit_capability *capability)
{
    const bool kept[2] = {selection[0] != NONE, selection[1] != NONE};
    const bool words = t->first != t->last;
    *capability = nothing_written(t);
    selection[0] = kept[0] ? selection[0] : selection_end(t, false);
    selection[1] = kept[1] ? selection[1] : selection_end(t, true);
    edits->length = bytes->length = 0;
    if (!t->changes || !words)
    {
        return LITRYN_OK;
    }
    format_writer w = {.t = t, .from = selection[0]};
    litryn_vector made = {0};

    struct
    {
        litryn_vector *vector;
        size_t size, alignment;
    } const owned[] = {{&w.patches, sizeof(format_patch), _Alignof(format_patch)},
                       {&w.parted, sizeof(size_t), _Alignof(size_t)},
                       {&w.spelled, 1, 1},
                       {&w.gone, sizeof(size_t), _Alignof(size_t)},
                       {&made, sizeof(litryn_source_edit), _Alignof(litryn_source_edit)}};

    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(owned) / sizeof(*owned); ++i)
    {
        r = litryn_vector_init(owned[i].vector, t->request.allocator, owned[i].size,
                               owned[i].alignment);
    }
    for (size_t i = 0; r == LITRYN_OK && i <= t->pieces.length; ++i)
    {
        r = gap_write(&w, i);
        r = r == LITRYN_OK && i < t->pieces.length ? bars_write(&w, i) : r;
    }
    r = r == LITRYN_OK ? comments_kept(&w) : r;
    r = r == LITRYN_OK ? edits_make(&w, &made) : r;
    r = r == LITRYN_OK ? edits_join(t, &made, edits, bytes) : r;
    *capability = w.refused       ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA
                  : edits->length ? LITRYN_AUTHORED_EDIT_CAPABLE
                                  : nothing_written(t);
    bool ended = false, escaped = false;
    if (r == LITRYN_OK && edits->length && !w.refused)
    {
        r = seams_settle(t, edits, selection, &ended, &escaped, capability);
    }
    if (*capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        selection_move(edits, selection, kept, ended, escaped || w.barred);
    }
    else
    {
        edits->length = 0;
    }
    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        litryn_vector_destroy(owned[i].vector);
    }
    return r;
}
