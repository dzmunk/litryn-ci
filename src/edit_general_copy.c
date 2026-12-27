#include "edit_general_internal.h"

#include "edit_fragment.h"
#include "litryn/source.h"
#include "litryn/vector.h"

#include <string.h>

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
    litryn_result r =
        litryn_general_kept_spelling(c, path, level, at, to, NULL, 0, &spelling, &spelled);
    for (size_t k = level; r == LITRYN_OK && k < path->depth; ++k)
    {
        const scope *s = &path->at[k];
        const bool inner = k + 1 == path->depth;
        r = s->kind == SCOPE_VERBATIM
                ? litryn_general_reopen_scope(c, s, at, out)
                : litryn_general_open_scope(c, s, inner ? spelled : NULL, false, out);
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
    litryn_result r =
        litryn_general_kept_spelling(c, path, level, from, at, NULL, 0, &spelling, &spelled);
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
        r = r == LITRYN_OK
                ? litryn_general_close_scope(c, s, inner ? spelled : NULL, s->open_end, false, out)
                : r;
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
    const size_t common = litryn_general_scopes_common(&pa, &pb);
    if (!common)
    {
        return r;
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
